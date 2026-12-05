#include "x11_pixmap.hpp"

#include <X11/Xlib.h>
#include <xcb/present.h>
#include <xcb/xfixes.h>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <limits>
#include <poll.h>
#include <sys/socket.h>

namespace ps2::renderer::x11 {
namespace {

template<class T>
auto reply(T* value) {
    return std::unique_ptr<T, decltype(&std::free)>(value, std::free);
}

bool remote(Display* display) {
    sockaddr_storage address{};
    socklen_t size = sizeof(address);
    return display && getpeername(ConnectionNumber(display),
        reinterpret_cast<sockaddr*>(&address), &size) == 0 &&
        (address.ss_family == AF_INET || address.ss_family == AF_INET6);
}

bool bgra_visual(xcb_connection_t* connection, xcb_visualid_t id) {
    const auto* setup = xcb_get_setup(connection);
    if (setup->image_byte_order != XCB_IMAGE_ORDER_LSB_FIRST) return false;
    bool bgra = false;
    for (auto f = xcb_setup_pixmap_formats_iterator(setup); f.rem; xcb_format_next(&f))
        if (f.data->depth == 24 && f.data->bits_per_pixel == 32 && f.data->scanline_pad == 32) bgra = true;
    if (!bgra) return false;
    for (auto s = xcb_setup_roots_iterator(setup); s.rem; xcb_screen_next(&s))
        for (auto d = xcb_screen_allowed_depths_iterator(s.data); d.rem; xcb_depth_next(&d)) {
            if (d.data->depth != 24) continue;
            for (auto v = xcb_depth_visuals_iterator(d.data); v.rem; xcb_visualtype_next(&v))
                if (v.data->visual_id == id) return v.data->_class == XCB_VISUAL_CLASS_TRUE_COLOR &&
                    v.data->red_mask == 0xff0000 && v.data->green_mask == 0x00ff00 && v.data->blue_mask == 0x0000ff;
        }
    return false;
}

} // namespace

struct Pixmap::Connection {
    xcb_connection_t* x{};
    xcb_window_t window{};
    xcb_pixmap_t pixels{};
    xcb_gcontext_t gc{};
    xcb_present_event_t events{};
    xcb_xfixes_region_t region{};
    unsigned width{}, height{}, maximum_bytes{}, serial{};
    unsigned char opcode{};
    bool refresh = true, installed = false, complete = false, idle = false, skipped = false;
    bool alive = true, viewable = true, extent_matches = true;

    ~Connection() { if (x) xcb_disconnect(x); }
    bool checked(xcb_void_cookie_t request) {
        return !reply(xcb_request_check(x, request)) && !xcb_connection_has_error(x);
    }
    void event(const xcb_generic_event_t& event) {
        switch (event.response_type & 0x7f) {
        case 0: case XCB_DESTROY_NOTIFY: alive = false; break;
        case XCB_UNMAP_NOTIFY: viewable = false; break;
        case XCB_MAP_NOTIFY: viewable = true; refresh = true; break;
        case XCB_EXPOSE: case XCB_VISIBILITY_NOTIFY: case XCB_REPARENT_NOTIFY: refresh = true; break;
        case XCB_CONFIGURE_NOTIFY: {
            const auto& config = reinterpret_cast<const xcb_configure_notify_event_t&>(event);
            extent_matches = config.width == width && config.height == height;
            break;
        }
        case XCB_GE_GENERIC: {
            const auto& ge = reinterpret_cast<const xcb_ge_generic_event_t&>(event);
            if (ge.extension != opcode) break;
            if (ge.event_type == XCB_PRESENT_COMPLETE_NOTIFY) {
                const auto& done = reinterpret_cast<const xcb_present_complete_notify_event_t&>(event);
                if (done.event == events && done.window == window && done.serial == serial &&
                    done.kind == XCB_PRESENT_COMPLETE_KIND_PIXMAP) {
                    complete = true;
                    skipped = done.mode == XCB_PRESENT_COMPLETE_MODE_SKIP;
                }
            } else if (ge.event_type == XCB_PRESENT_IDLE_NOTIFY) {
                const auto& release = reinterpret_cast<const xcb_present_idle_notify_event_t&>(event);
                if (release.event == events && release.window == window && release.serial == serial &&
                    release.pixmap == pixels) idle = true;
            }
            break;
        }
        }
    }

    WindowStatus drain() {
        while (auto value = reply(xcb_poll_for_event(x))) event(*value);
        if (!alive || xcb_connection_has_error(x)) return WindowStatus::lost;
        if (!extent_matches) return WindowStatus::resized;
        return viewable ? WindowStatus::ready : WindowStatus::hidden;
    }

    bool await_presentation() {
        // The X server reads a pixmap asynchronously. Completion identifies
        // the actual presentation; Idle grants permission to change its pixels.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        pollfd fd{xcb_get_file_descriptor(x), POLLIN, 0};
        for (;;) {
            if (drain() != WindowStatus::ready) return false;
            if (complete && idle) return !skipped;
            const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now()).count();
            if (remaining <= 0) return false;
            if (poll(&fd, 1, static_cast<int>(remaining)) < 0 && errno != EINTR) return false;
        }
    }
};

Pixmap::Pixmap(std::unique_ptr<Connection> c) : connection_(std::move(c)) {}
Pixmap::~Pixmap() = default;

std::unique_ptr<Pixmap> Pixmap::open(void* native_display, std::uint64_t window,
                                    unsigned width, unsigned height) {
    auto* display = static_cast<Display*>(native_display);
    if (!remote(display) || !window || window > UINT32_MAX || !width || !height ||
        width > INT16_MAX || height > INT16_MAX) return {};
    auto c = std::make_unique<Connection>();
    c->x = xcb_connect(DisplayString(display), nullptr);
    if (!c->x || xcb_connection_has_error(c->x)) return {};
    c->window = static_cast<xcb_window_t>(window);
    c->width = width; c->height = height;
    auto* x = c->x;
    const auto* present = xcb_get_extension_data(x, &xcb_present_id);
    if (!present || !present->present) return {};
    c->opcode = present->major_opcode;
    const auto version = reply(xcb_present_query_version_reply(x, xcb_present_query_version(x, 1, 0), nullptr));
    const auto fixes = reply(xcb_xfixes_query_version_reply(x, xcb_xfixes_query_version(x, 2, 0), nullptr));
    const auto attributes = reply(xcb_get_window_attributes_reply(x, xcb_get_window_attributes(x, c->window), nullptr));
    const auto geometry = reply(xcb_get_geometry_reply(x, xcb_get_geometry(x, c->window), nullptr));
    if (!version || !fixes || fixes->major_version < 2 || !attributes || !geometry ||
        geometry->width != width || geometry->height != height || geometry->depth != 24 ||
        !bgra_visual(x, attributes->visual)) return {};
    c->viewable = attributes->map_state == XCB_MAP_STATE_VIEWABLE;
    // BigRequests adds a length word outside the ordinary PutImage header.
    const auto maximum = std::uint64_t(xcb_get_maximum_request_length(x)) * 4;
    const auto overhead = sizeof(xcb_put_image_request_t) + 4;
    if (maximum < overhead + width * 4) return {};
    c->maximum_bytes = static_cast<unsigned>(std::min<std::uint64_t>(maximum - overhead, UINT32_MAX));
    c->pixels = xcb_generate_id(x);
    c->gc = xcb_generate_id(x);
    c->region = xcb_generate_id(x);
    c->events = xcb_generate_id(x);
    const auto mask = std::uint32_t(XCB_EVENT_MASK_EXPOSURE | XCB_EVENT_MASK_VISIBILITY_CHANGE | XCB_EVENT_MASK_STRUCTURE_NOTIFY);
    if (!c->checked(xcb_create_pixmap_checked(x, 24, c->pixels, c->window, width, height)) ||
        !c->checked(xcb_create_gc_checked(x, c->gc, c->pixels, 0, nullptr)) ||
        !c->checked(xcb_xfixes_create_region_checked(x, c->region, 0, nullptr)) ||
        !c->checked(xcb_change_window_attributes_checked(x, c->window, XCB_CW_EVENT_MASK, &mask)) ||
        !c->checked(xcb_present_select_input_checked(x, c->events, c->window,
            XCB_PRESENT_EVENT_MASK_COMPLETE_NOTIFY | XCB_PRESENT_EVENT_MASK_IDLE_NOTIFY))) return {};
    return std::unique_ptr<Pixmap>(new Pixmap(std::move(c)));
}

WindowStatus Pixmap::status() { return connection_->drain(); }

bool Pixmap::present(Rectangle area, std::span<const std::uint8_t> bgra) {
    auto& c = *connection_;
    if (c.drain() != WindowStatus::ready) return false;
    const bool changed = !bgra.empty();
    if (changed) {
        if (!area.width || !area.height || area.x > c.width || area.y > c.height ||
            area.width > c.width - area.x || area.height > c.height - area.y ||
            bgra.size() != std::size_t(area.width) * area.height * 4 ||
            (!c.installed && (area.width != c.width || area.height != c.height))) return false;
        const unsigned pitch = area.width * 4;
        const unsigned max_rows = c.maximum_bytes / pitch;
        for (unsigned row = 0; row < area.height;) {
            const unsigned rows = std::min(max_rows, area.height - row);
            xcb_put_image(c.x, XCB_IMAGE_FORMAT_Z_PIXMAP, c.pixels, c.gc, area.width, rows,
                area.x, area.y + row, 0, 24, rows * pitch, bgra.data() + std::size_t(row) * pitch);
            row += rows;
        }
    } else {
        if (!c.installed) return false;
        area = {0, 0, 1, 1};
    }
    const bool full = c.refresh || (area.width == c.width && area.height == c.height);
    if (!full) {
        const xcb_rectangle_t rect{static_cast<std::int16_t>(area.x), static_cast<std::int16_t>(area.y),
            static_cast<std::uint16_t>(area.width), static_cast<std::uint16_t>(area.height)};
        xcb_xfixes_set_region(c.x, c.region, 1, &rect);
    }
    c.refresh = false; c.complete = c.idle = c.skipped = false;
    xcb_present_pixmap(c.x, c.window, c.pixels, ++c.serial, XCB_NONE, full ? XCB_NONE : c.region,
        0, 0, XCB_NONE, XCB_NONE, XCB_NONE, XCB_PRESENT_OPTION_COPY, 0, 0, 0, 0, nullptr);
    if (xcb_flush(c.x) <= 0 || !c.await_presentation()) return false;
    c.installed = true;
    return true;
}
} // namespace ps2::renderer::x11
