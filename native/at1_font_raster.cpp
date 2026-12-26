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
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ps2::at1_text::font_backend {
namespace {
bool owned_scalar(char32_t c) {
    return (c >= 0x410 && c <= 0x44f) || c == 0x401 || c == 0x451 || c == 0x2026 || c == 0x2116 ||
           c == U'«' || c == U'»' || (c >= 0x20 && c <= 0x7e);
}
#ifdef _WIN32
using Bytes = std::vector<std::uint8_t>;
constexpr std::size_t kMaxFont = 16u << 20;
struct FileStamp {
    BY_HANDLE_FILE_INFORMATION id{};
    FILE_BASIC_INFO basic{};
    bool operator==(const FileStamp &o) const {
        return id.dwVolumeSerialNumber == o.id.dwVolumeSerialNumber &&
            id.nFileIndexHigh == o.id.nFileIndexHigh && id.nFileIndexLow == o.id.nFileIndexLow &&
            id.nFileSizeHigh == o.id.nFileSizeHigh && id.nFileSizeLow == o.id.nFileSizeLow &&
            basic.CreationTime.QuadPart == o.basic.CreationTime.QuadPart &&
            basic.LastWriteTime.QuadPart == o.basic.LastWriteTime.QuadPart &&
            basic.ChangeTime.QuadPart == o.basic.ChangeTime.QuadPart &&
            basic.FileAttributes == o.basic.FileAttributes;
    }
};
struct SourceFile {
    HANDLE handle = INVALID_HANDLE_VALUE;
    FileStamp stamp{};
    ~SourceFile() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
    SourceFile() = default;
    SourceFile(const SourceFile &) = delete;
    SourceFile &operator=(const SourceFile &) = delete;
    bool snapshot(FileStamp &s) const {
        return GetFileInformationByHandle(handle, &s.id) &&
            GetFileInformationByHandleEx(handle, FileBasicInfo, &s.basic, sizeof s.basic);
    }
    bool open(const std::filesystem::path &path, std::string &error) {
        // Deny write/delete while registered. Reopening the pathname on each call
        // also detects replacement/repointing (including a WSL-side replacement).
        handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE || !snapshot(stamp) ||
            (stamp.id.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
            stamp.id.nFileSizeHigh || stamp.id.nFileSizeLow > kMaxFont ||
            path.extension() != L".ttf") {
            error = "private bundled TTF required";
            return false;
        }
        return true;
    }
    bool read(Bytes &bytes, std::string &error) const {
        bytes.resize(stamp.id.nFileSizeLow);
        DWORD n = 0;
        if (!ReadFile(handle, bytes.data(), DWORD(bytes.size()), &n, nullptr) || n != bytes.size()) {
            error = "private TTF read failed";
            return false;
        }
        FileStamp after;
        if (!snapshot(after) || !(stamp == after)) {
            error = "private TTF changed during read";
            return false;
        }
        return true;
    }
};
std::wstring wide(const std::string &s) {
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0);
    std::wstring result(n, L'\0');
    if (n) MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), result.data(), n);
    return result;
}
bool font_face(const NativeFontConfig &font, std::wstring &face, std::string &error) {
    if (font.weight < 100 || font.weight > 900 || font.em < 1 || font.em > 24 || font.baseline < 0 || font.baseline > 24 ||
        font.face.empty() || font.face.find('\0') != std::string::npos) {
        error = "invalid exact font metrics"; return false;
    }
    face = wide(font.face);
    if (face.empty() || face.size() >= LF_FACESIZE) { error = "font UTF8/face bound"; return false; }
    return true;
}
struct Session {
    NativeFontConfig config;
    std::unique_ptr<SourceFile> source;
    Bytes supplied, bitmap;
    HANDLE memory{};
    HDC dc{};
    HFONT font{};
    HGDIOBJ old{};
    ~Session() {
        // Deselect/delete every GDI consumer BEFORE unregistering the font or
        // releasing its bytes/pinned file. Also runs for partial initialization.
        if (dc && old && old != HGDI_ERROR) SelectObject(dc, old);
        if (font) DeleteObject(font);
        if (dc) DeleteDC(dc);
        if (memory) RemoveFontMemResourceEx(memory);
    }
    bool initialize(const std::wstring &face_name, std::string &error) {
        if (!source->read(supplied, error)) return false;
        DWORD count = 0;
        memory = AddFontMemResourceEx(supplied.data(), DWORD(supplied.size()), nullptr, &count);
        if (!memory || !count) { error = "AddFontMemResourceEx private registration failed"; return false; }
        dc = CreateCompatibleDC(nullptr);
        if (!dc) { error = "CreateCompatibleDC failed"; return false; }
        font = CreateFontW(-config.em, 0, 0, 0, config.weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                          OUT_TT_ONLY_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, face_name.c_str());
        if (!font) { error = "CreateFontW exact face failed"; return false; }
        old = SelectObject(dc, font);
        if (!old || old == HGDI_ERROR) { error = "SelectObject failed"; return false; }
        wchar_t face[64]{};
        if (!GetTextFaceW(dc, 64, face) || lstrcmpW(face, face_name.c_str()) != 0) {
            error = "exact font face substitution refused"; return false;
        }
        TEXTMETRICW tm{};
        if (!GetTextMetricsW(dc, &tm)) { error = "GetTextMetricsW failed"; return false; }
        auto be16 = [&](std::size_t p) -> unsigned {
            if (p > supplied.size() || supplied.size() - p < 2) throw std::runtime_error("TTF field bound");
            return unsigned(supplied[p]) * 256 + supplied[p + 1];
        };
        auto be32 = [&](std::size_t p) -> std::uint32_t { return (std::uint32_t(be16(p)) << 16) | be16(p + 2); };
        bool actual_weight = false;
        const auto tables = be16(4);
        for (unsigned i = 0; i < tables; ++i) {
            const std::size_t p = 12 + std::size_t(i) * 16;
            if (be32(p) != 0x4f532f32) continue;
            const auto at = be32(p + 8), size = be32(p + 12);
            if (at > supplied.size() || size > supplied.size() - at || size < 6)
                throw std::runtime_error("OS/2 table bound");
            actual_weight = int(be16(at + 4)) == config.weight;
        }
        if (!actual_weight) { error = "exact intrinsic TTF weight mismatch (synthetic weight refused)"; return false; }
        const auto n = GetFontData(dc, 0, 0, nullptr, 0);
        if (n == GDI_ERROR || n != supplied.size()) { error = "selected font is not the bundled TTF"; return false; }
        Bytes actual(n);
        if (GetFontData(dc, 0, 0, actual.data(), n) != n || actual != supplied) {
            error = "selected private font data drift/substitution"; return false;
        }
        FileStamp after;
        if (!source->snapshot(after) || !(source->stamp == after)) {
            error = "private TTF changed during registration"; return false;
        }
        if (tm.tmWeight != config.weight || tm.tmHeight - tm.tmInternalLeading != config.em) {
            error = "exact font weight/em mismatch"; return false;
        }
        return true;
    }
    template<unsigned Scale, class TileType>
    bool glyph(char32_t c, TileType &out, std::string &error, NativeGlyphMetrics *metrics, int pen_inset) {
        constexpr int side = 24 * Scale;
        const wchar_t ch = wchar_t(c);
        WORD index = 0xffff;
        if (GetGlyphIndicesW(dc, &ch, 1, &index, GGI_MARK_NONEXISTING_GLYPHS) == GDI_ERROR || index == 0xffff || !index) {
            error = "missing actual private font glyph"; return false;
        }
        MAT2 matrix{{0,1},{0,0},{0,0},{0,1}};
        GLYPHMETRICS gm{};
        if (c == U' ' || (Scale == 4 && c == U'　')) {
            if (GetGlyphOutlineW(dc, index, GGO_METRICS | GGO_GLYPH_INDEX, &gm, 0, nullptr, &matrix) == GDI_ERROR || gm.gmCellIncX <= 0 || gm.gmCellIncX > side) {
                error = "blank advance bound"; return false;
            }
            if (metrics) *metrics = {int(gm.gmCellIncX), 0};
            return true;
        }
        constexpr UINT flags = GGO_GRAY8_BITMAP | GGO_GLYPH_INDEX;
        auto outline_size = [&] { return GetGlyphOutlineW(dc, index, flags, &gm, 0, nullptr, &matrix); };
        auto bytes = outline_size();
        if constexpr (Scale == 1) {
            if (c == U'№' && bytes != GDI_ERROR) {
                // PT Serif Caption's № is wider than the guest cell at its
                // shipped em. Fit only this outline horizontally; preserve
                // the selected face, its vertical metrics and the pen inset.
                const int bearing = config.proportional ? int(gm.gmptGlyphOrigin.x) + pen_inset : 0;
                const int width = std::max(int(gm.gmCellIncX), int(gm.gmBlackBoxX) + bearing);
                if (width > side) {
                    // Leave one pixel for GDI's integral metrics rounding.
                    matrix.eM11 = {WORD((side - 1) * 65536u / unsigned(width)), 0};
                    bytes = outline_size();
                }
            }
        }
        if (bytes == GDI_ERROR || !bytes || bytes > 65536) { error = "unavailable glyph outline"; return false; }
        const int x = config.proportional ? int(gm.gmptGlyphOrigin.x) + pen_inset : (side - int(gm.gmBlackBoxX)) / 2;
        int y = config.baseline - gm.gmptGlyphOrigin.y;
        if (c == U'…') {
            // Japanese faces (including the bundled Mplus) place U+2026 at
            // midline. This PRIVATE translated glyph keeps its actual outline,
            // horizontal bearing and advance, but aligns its ink bottom to the
            // same face's period. Never touch the retail 8163 glyph/cache key.
            const wchar_t period = L'.'; WORD dot = 0xffff; GLYPHMETRICS dm{};
            if (GetGlyphIndicesW(dc, &period, 1, &dot, GGI_MARK_NONEXISTING_GLYPHS) == GDI_ERROR ||
                dot == 0xffff || !dot || GetGlyphOutlineW(dc, dot, GGO_METRICS | GGO_GLYPH_INDEX,
                    &dm, 0, nullptr, &matrix) == GDI_ERROR || !dm.gmBlackBoxY) {
                error = "ellipsis period baseline unavailable"; return false;
            }
            y = config.baseline - int(dm.gmptGlyphOrigin.y) + int(dm.gmBlackBoxY) - int(gm.gmBlackBoxY);
        }
        if (gm.gmCellIncX <= 0 || gm.gmCellIncX > side) { error = "glyph advance bound"; return false; }
        if (metrics) *metrics = {int(gm.gmCellIncX), int(gm.gmptGlyphOrigin.x) + int(gm.gmBlackBoxX) + (config.proportional ? pen_inset : 0)};
        if (x < 0 || y < 0 || x + gm.gmBlackBoxX > side || y + gm.gmBlackBoxY > side) {
            error = "glyph would crop outside " + std::to_string(side) + "x" + std::to_string(side) + ": " + std::to_string(x) + "," + std::to_string(y) + " + " +
                std::to_string(gm.gmBlackBoxX) + "," + std::to_string(gm.gmBlackBoxY); return false;
        }
        bitmap.resize(bytes);
        if (GetGlyphOutlineW(dc, index, flags, &gm, bytes, bitmap.data(), &matrix) == GDI_ERROR) {
            error = "glyph outline read failed"; return false;
        }
        const auto stride = (gm.gmBlackBoxX + 3) & ~3u;
        if (std::uint64_t(stride) * gm.gmBlackBoxY > bytes) { error = "glyph bitmap stride bound"; return false; }
        for (unsigned row = 0; row < gm.gmBlackBoxY; ++row) for (unsigned col = 0; col < gm.gmBlackBoxX; ++col) {
            const auto v = bitmap[row * stride + col];
            if (v > 64) { error = "GDI gray level bound"; out.fill(0); return false; }
            const unsigned px = unsigned(x) + col, py = unsigned(y) + row, n = (unsigned(v) * 15 + 32) / 64;
            out[py * (side/2) + px / 2] |= std::uint8_t(n << ((px % 2) * 4));
        }
        if (std::all_of(out.begin(), out.end(), [](auto b) { return b == 0; })) { error = "empty actual glyph"; return false; }
        return true;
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
        const int advance=(glyph.advance+32)/64;
        if(advance<1 || advance>side){error="portable glyph advance bound";return false;}
        if(c==U' '){if(metrics)*metrics={advance,0};return true;}
        const int w=int(glyph.width),h=int(glyph.height);
        const int x=font.proportional?glyph.x+pen_inset:(side-w)/2;
        int y=font.baseline+glyph.y;
        if(c==U'…'){
            const auto period=face.rasterize_pixels(U'.',unsigned(font.em));
            y=font.baseline+period.y+int(period.height)-h;
        }
        if(x<0 || y<0 || x+w>side || y+h>side){error="portable glyph would crop: "+std::to_string(c);return false;}
        for(int row=0;row<h;++row)for(int col=0;col<w;++col) {
            const auto a=(unsigned(glyph.alpha[row*w+col])*15+127)/255;
            const int px=x+col;
            out[(y+row)*(side/2)+px/2]|=std::uint8_t(a<<((px&1)*4));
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
