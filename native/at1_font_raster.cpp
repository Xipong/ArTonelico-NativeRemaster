#include "at1_font_raster.hpp"
#include <algorithm>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>
#if defined(__linux__) && defined(AT1_PC_FONT_SHA256)
#include "at1_caption_outline.hpp"
#endif
#ifdef _WIN32
#include "ps2/font_gdi.hpp"
#endif

namespace ps2::at1_text::font_backend {
namespace {
bool owned_scalar(char32_t c) {
    return (c >= 0x410 && c <= 0x44f) || c == 0x401 || c == 0x451 || c == 0x2026 || c == 0x2116 ||
           c == U'«' || c == U'»' || c == U'„' || c == U'“' || (c >= 0x20 && c <= 0x7e);
}
#ifdef _WIN32
using ps2::font::gdi::SourceFile;
bool font_face(const NativeFontConfig &font, std::wstring &face, std::string &error) {
    if (font.weight < 100 || font.weight > 900 || font.em < 1 || font.em > 24 || font.baseline < 0 || font.baseline > 24 ||
        font.face.empty() || font.face.find('\0') != std::string::npos) {
        error = "invalid exact font metrics"; return false;
    }
    face = ps2::font::gdi::wide(font.face);
    if (face.empty() || face.size() >= LF_FACESIZE) { error = "font UTF8/face bound"; return false; }
    return true;
}
struct Session {
    NativeFontConfig config;
    std::unique_ptr<SourceFile> source;
    ps2::font::gdi::PrivateFont face;

    bool initialize(const std::wstring &name, std::string &error) {
        return face.initialize(*source, name, config.weight, config.em, error);
    }
    template<unsigned Scale, class TileType>
    bool glyph(char32_t c, TileType &out, std::string &error, NativeGlyphMetrics *metrics, int pen_inset) {
        // Fit PT Serif Caption's wide numero sign only in the guest cell.
        // Translated ellipsis follows the period, not the Japanese midline.
        const ps2::font::gdi::Placement placement{
            config.baseline, pen_inset, config.proportional,
            c == U' ' || (Scale == 4 && c == U'　'),
            Scale == 1 && c == U'№', c == U'…' ? U'.' : U'\0'};
        return face.glyph<24 * Scale>(c, placement, out, error, metrics);
    }
};
// The finite translated alphabet is shared by all three cold consumers.
// No glyph or pathname receipt escapes this transaction.
struct ColdGlyph {
    char32_t scalar{};
    int inset{};
    Tile tile{};
    NativeGlyphMetrics metrics{};
};
struct ColdBatch {
    bool active{};
    std::unique_ptr<Session> session;
    std::vector<ColdGlyph> glyphs;
};
thread_local ColdBatch cold_batch;
std::unique_ptr<Session> &label_session(LabelFont role) {
    thread_local std::unique_ptr<Session> menu, dialogue;
    return role == LabelFont::translated_dialogue ? dialogue : menu;
}
#elif defined(__linux__) && defined(AT1_PC_FONT_SHA256)
namespace outline=::at1::caption_outline;
struct PortableFace {
    const NativeFontConfig config;
    const std::vector<std::uint8_t> bytes;
    const outline::Font face;
    explicit PortableFace(const NativeFontConfig &c)
        : config(c),bytes(outline::read_bundled_face(c.file)),face(bytes,outline::bundled_face) {}
};
thread_local bool portable_cold=false;
thread_local std::unique_ptr<PortableFace> portable_batch;
#endif
} // namespace

ColdRasterScope::ColdRasterScope() {
#ifdef _WIN32
    if (cold_batch.active) throw std::logic_error("nested cold font preparation");
    cold_batch.active=true;
    active_=true;
#elif defined(__linux__) && defined(AT1_PC_FONT_SHA256)
    if(portable_cold) throw std::logic_error("nested cold font preparation");
    portable_cold=active_=true;
#endif
}
ColdRasterScope::~ColdRasterScope() {
#ifdef _WIN32
    if (active_) cold_batch={};
#elif defined(__linux__) && defined(AT1_PC_FONT_SHA256)
    if(active_){portable_batch.reset();portable_cold=false;}
#endif
}
bool ColdRasterScope::finish(std::string &error) {
#ifdef _WIN32
    if (active_ && cold_batch.session) {
        const auto &session=*cold_batch.session;
        SourceFile current;
        if (!current.open(session.config.file,error)) return false;
        if (!(current.stamp==session.source->stamp)) {
            error="private TTF changed during cold text preparation";
            return false;
        }
    }
    if (active_) cold_batch={};
    active_=false;
#elif defined(__linux__) && defined(AT1_PC_FONT_SHA256)
    try {
        if(active_ && portable_batch &&
           outline::read_bundled_face(portable_batch->config.file)!=portable_batch->bytes) {
            error="private TTF changed during cold text preparation";return false;
        }
    } catch(const std::exception &e) {error=e.what();return false;}
    if(active_){portable_batch.reset();portable_cold=active_=false;}
#else
    (void)error;
#endif
    return true;
}

bool rasterize(char32_t c, const NativeFontConfig &font, Tile &out, std::string &error,
               NativeGlyphMetrics *metrics, int pen_inset) {
    out.fill(0);
    error.clear();
    if (!owned_scalar(c)) { error = "not an owned Russian/ASCII/punctuation glyph"; return false; }
#ifdef _WIN32
    // Thread-local HDC ownership, bounded to one configuration; no global lock,
    // installed-font mutation, unbounded glyph map or default-Japanese work.
    static thread_local std::unique_ptr<Session> cached;
    try {
        if (pen_inset < 0 || pen_inset > 1) { error = "invalid glyph pen inset"; return false; }
        if (font.file.empty()) {
            cached.reset();
            error = "private bundled TTF required";
            return false;
        }
        if (cold_batch.active) {
            auto &batch=cold_batch;
            if (!batch.session) {
                std::wstring face;
                if (!font_face(font,face,error)) return false;
                auto next=std::make_unique<Session>();
                next->config=font;
                next->config.file=std::filesystem::absolute(font.file);
                next->source=std::make_unique<SourceFile>();
                if (!next->source->open(next->config.file,error) || !next->initialize(face,error)) return false;
                batch.glyphs.reserve(2*(95+66+2));
                batch.session=std::move(next);
            }
            // Bootstrap passes the same immutable font configuration through
            // core, UI and names. A foreign face cannot borrow these tiles.
            auto key=font;
            if (key.file!=batch.session->config.file) key.file=std::filesystem::absolute(key.file);
            if (batch.session->config != key) {
                error="cold text consumers selected different fonts"; return false;
            }
            const auto inset=font.proportional ? pen_inset : 0;
            const auto found=std::find_if(batch.glyphs.begin(),batch.glyphs.end(),[&](const ColdGlyph &g) {
                return g.scalar==c && g.inset==inset;
            });
            if (found!=batch.glyphs.end()) {
                out=found->tile;if(metrics)*metrics=found->metrics;return true;
            }
            ColdGlyph glyph;glyph.scalar=c;glyph.inset=inset;
            if (!batch.session->glyph<1>(c,glyph.tile,error,&glyph.metrics,inset)) return false;
            out=glyph.tile;if(metrics)*metrics=glyph.metrics;
            batch.glyphs.push_back(std::move(glyph));
            return true;
        }
        std::wstring face;
        if (!font_face(font, face, error)) return false;
        NativeFontConfig key = font;
        key.file = std::filesystem::absolute(key.file);
        auto source = std::make_unique<SourceFile>();
        if (!source->open(key.file, error)) { cached.reset(); return false; }
        if (!cached || cached->config != key || !(cached->source->stamp == source->stamp)) {
            cached.reset(); // unregister the old face before selecting a replacement
            auto next = std::make_unique<Session>();
            next->config = std::move(key);
            next->source = std::move(source);
            if (!next->initialize(face, error)) return false;
            cached = std::move(next);
        }
        return cached->glyph<1>(c, out, error, metrics, pen_inset);
    } catch (const std::exception &e) {
        cached.reset(); error = e.what(); return false;
    }
#elif defined(__linux__) && defined(AT1_PC_FONT_SHA256)
    try {
        constexpr int side=24;
        if(pen_inset<0 || pen_inset>1 || font.em<8 || font.em>24 || font.baseline<0 || font.baseline>24){
            error="invalid portable glyph metrics";return false;
        }
        std::unique_ptr<PortableFace> one;
        if(!portable_cold)one=std::make_unique<PortableFace>(font);
        else if(!portable_batch)portable_batch=std::make_unique<PortableFace>(font);
        if(portable_cold && portable_batch->config!=font){
            error="cold text consumers selected different fonts";return false;
        }
        const auto &face=(portable_cold?portable_batch:one)->face;
        const auto glyph=face.rasterize_pixels(c,unsigned(font.em));
        const int advance=glyph.advance_pixels();
        if(advance<1 || advance>side){error="portable glyph advance bound";return false;}
        if(c==U' '){if(metrics)*metrics={advance,0};return true;}
        const int w=int(glyph.width),h=int(glyph.height);
        const int x=font.proportional?glyph.x+pen_inset:(side-w)/2;
        int y=font.baseline+glyph.y;
        if(c==U'…'){
            const auto period=face.rasterize_pixels(U'.',unsigned(font.em));
            y=font.baseline+period.y+int(period.height)-h;
        }
        if (!ps2::font::pack_alpha4<side>(glyph.bitmap(), x, y, out)) {
            error="portable glyph would crop: "+std::to_string(c);return false;
        }
        if(std::none_of(out.begin(),out.end(),[](auto n){return n!=0;})){error="empty actual portable glyph";return false;}
        if(metrics)*metrics={advance,x+w};
        return true;
    } catch(const std::exception &e) {error=e.what();return false;}
#else
    (void)font; (void)metrics; (void)pen_inset;
    error = "actual Windows GDI required"; return false;
#endif
}

bool prepare_label(const NativeFontConfig &font, std::string &error, LabelFont role) {
    error.clear();
#ifdef _WIN32
    auto &session = label_session(role);
    session.reset();
    try {
        if (font.file.empty()) { error = "private label face required"; return false; }
        std::wstring face;
        if (!font_face(font, face, error)) return false;
        auto next = std::make_unique<Session>();
        next->config = font;
        next->config.file = std::filesystem::absolute(font.file);
        next->config.em *= 4;
        next->config.baseline *= 4;
        next->source = std::make_unique<SourceFile>();
        if (!next->source->open(next->config.file, error) || !next->initialize(face, error)) return false;
        session = std::move(next);
        return true;
    } catch (const std::exception &e) {
        error = e.what(); return false;
    }
#else
    (void)font; (void)role;
    error = "actual Windows GDI required"; return false;
#endif
}

bool rasterize_label(char32_t c, LabelTile &out,
                     std::string &error, NativeGlyphMetrics &metrics, LabelFont role) {
    out.fill(0);
    error.clear();
#ifdef _WIN32
    const auto &session = label_session(role);
    if (!session || c < 0x20 || c > 0xffff || (c >= 0xd800 && c <= 0xdfff)) {
        error = "prepared private label face and BMP scalar required"; return false;
    }
    try {
        return session->glyph<4>(c, out, error, &metrics, 4);
    } catch (const std::exception &e) {
        error = e.what(); return false;
    }
#else
    (void)c; (void)metrics; (void)role;
    error = "actual Windows GDI required"; return false;
#endif
}
} // namespace ps2::at1_text::font_backend
