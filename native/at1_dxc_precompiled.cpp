// Private wgpu-native dynamic DXC path; never named dxcompiler.dll.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <ole2.h>
#include <bcrypt.h>
#define DXC_API_IMPORT __declspec(dllexport)
#include <dxcapi.h>

#include "at1_dxc_precompiled.hpp"
#include "at1_dxc_precompiled_data.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <string_view>

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace at1::dxc_precompiled {
namespace {
static_assert(sorted_unique(kBytecodes), "DXC keys must be strictly sorted and unique");
static_assert(sizeof(wchar_t) == 2 && std::endian::native == std::endian::little);

class Sha256Algorithm {
    BCRYPT_ALG_HANDLE handle_{};
public:
    Sha256Algorithm() noexcept { BCryptOpenAlgorithmProvider(&handle_, BCRYPT_SHA256_ALGORITHM, nullptr, 0); }
    Sha256Algorithm(const Sha256Algorithm &) = delete;
    Sha256Algorithm &operator=(const Sha256Algorithm &) = delete;
    ~Sha256Algorithm() { if (handle_) BCryptCloseAlgorithmProvider(handle_, 0); }
    BCRYPT_ALG_HANDLE get() const noexcept { return handle_; }
};

class Sha256 {
    BCRYPT_HASH_HANDLE handle_{};
    bool valid_;
public:
    explicit Sha256(const Sha256Algorithm &algorithm) noexcept
        : valid_(algorithm.get() && BCryptCreateHash(algorithm.get(), &handle_, nullptr, 0, nullptr, 0, 0) >= 0) {}
    Sha256(const Sha256 &) = delete;
    Sha256 &operator=(const Sha256 &) = delete;
    ~Sha256() { if (handle_) BCryptDestroyHash(handle_); }

    void add(const void *bytes, std::size_t size) noexcept {
        if (valid_ && size != 0)
            valid_ = size <= std::numeric_limits<ULONG>::max() && BCryptHashData(handle_,
                static_cast<PUCHAR>(const_cast<void *>(bytes)), static_cast<ULONG>(size), 0) >= 0;
    }
    template<class Integer> void add_le(Integer value) noexcept {
        // All scalar fields have explicit fixed widths at the call sites.
        add(&value, sizeof(value));
    }
    bool finish(Digest &result) noexcept {
        return valid_ && BCryptFinishHash(handle_, result.data(), static_cast<ULONG>(result.size()), 0) >= 0;
    }
};

bool ascii_identifier(std::wstring_view word) noexcept {
    if (word.empty() || (word.front() >= L'0' && word.front() <= L'9')) return false;
    return std::ranges::all_of(word, [](wchar_t c) {
        return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'z') ||
               (c >= L'A' && c <= L'Z') || c == L'_';
    });
}

bool key_for(const Sha256Algorithm &algorithm, const DxcBuffer *source, LPCWSTR *args, UINT32 argc, Digest &key) noexcept {
    if (!source || !source->Ptr || source->Size == 0 || source->Size > kMaxBlobSize ||
        source->Encoding != DXC_CP_UTF8 || !args || argc < 8 || argc > 9) return false;

    // Even with DxcBuffer, a positional source name can make DXC read that
    // path from disk. Admit only the pinned HAL sequence without such a name,
    // with or without its F16 suffix. Debug and other modes go to the vendor.
    std::array<std::wstring_view, 9> words;
    for (UINT32 i = 0; i < argc; ++i) {
        if (!args[i]) return false;
        std::size_t n = 0;
        while (n < 1024 && args[i][n] != L'\0') ++n;
        if (n == 0 || n == 1024) return false;
        words[i] = {args[i], n};
    }
    if (argc == 9 && words[8] != L"-enable-16bit-types") return false;
    const auto target = words[3];
    if (words[0] != L"-E" || !ascii_identifier(words[1]) || words[2] != L"-T" ||
        target.size() != 6 || (target[0] != L'c' && target[0] != L'v' && target[0] != L'p') ||
        target.substr(1, 4) != L"s_6_" || target[5] < L'0' || target[5] > L'9' ||
        words[4] != L"-HV" || words[5] != L"2018" ||
        words[6] != L"-no-warnings" || words[7] != L"-Ges") return false;

    Sha256 hash(algorithm);
    hash.add(kKeyTag, sizeof(kKeyTag));
    hash.add_le(std::uint32_t(source->Encoding));
    hash.add_le(std::uint64_t(source->Size));
    hash.add(source->Ptr, source->Size);
    hash.add_le(std::uint32_t(argc));
    for (const auto word : std::span(words).first(argc)) {
        hash.add_le(std::uint64_t(word.size()));
        hash.add(word.data(), word.size() * sizeof(wchar_t));
    }
    return hash.finish(key);
}

struct Lookup {
    Digest key{};
    const Entry *entry{};
    const char *status = "ineligible-arguments";
    bool keyed{};
};

Lookup find_bytecode(const Sha256Algorithm &algorithm, const DxcBuffer *source, LPCWSTR *args, UINT32 argc) noexcept {
    Lookup result;
    if (!key_for(algorithm, source, args, argc, result.key)) return result;
    result.keyed = true;
    result.status = "table-miss";
    const auto found = std::ranges::lower_bound(kBytecodes, result.key, {}, &Entry::key);
    if (found == kBytecodes.end() || found->key != result.key) return result;

    // An immutable entry that passed the byte check stays verified across
    // Compiler instances. Keep a retry available after a hashing failure.
    static std::array<std::atomic<bool>, kBytecodes.size()> verified{};
    auto &ready = verified[found - kBytecodes.begin()];
    if (!ready.load(std::memory_order_relaxed)) {
        result.status = "invalid-bytecode";
        const auto blob = found->blob;
        if (blob.size() < 32 || blob.size() > kMaxBlobSize || std::memcmp(blob.data(), "DXBC", 4) != 0) return result;
        std::uint32_t container_size;
        std::memcpy(&container_size, blob.data() + 24, sizeof(container_size));
        if (container_size != blob.size()) return result;
        Sha256 hash(algorithm);
        hash.add(blob.data(), blob.size());
        Digest digest;
        if (!hash.finish(digest) || digest != found->sha256) return result;
        ready.store(true, std::memory_order_relaxed);
    }
    result.entry = &*found;
    result.status = "hit";
    return result;
}

void report_compile(const Lookup &lookup, double vendor_ms) noexcept {
    char key[2 * Digest{}.size() + 1]{};
    if (lookup.keyed) {
        constexpr char hex[] = "0123456789abcdef";
        for (std::size_t i = 0; i < lookup.key.size(); ++i) {
            key[2 * i] = hex[lookup.key[i] >> 4];
            key[2 * i + 1] = hex[lookup.key[i] & 15];
        }
    }
    std::fprintf(stderr, "[at1-dxc-pack] compile=%s key=%s vendor_ms=%.3f\n",
                 lookup.status, lookup.keyed ? key : "-", vendor_ms);
}

class ReadFileHandle {
    HANDLE handle_;
public:
    explicit ReadFileHandle(const wchar_t *path) noexcept
        : handle_(CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                             FILE_FLAG_SEQUENTIAL_SCAN, nullptr)) {}
    ReadFileHandle(const ReadFileHandle &) = delete;
    ReadFileHandle &operator=(const ReadFileHandle &) = delete;
    ~ReadFileHandle() { if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_); }

    bool matches(const Sha256Algorithm &algorithm, const Digest &expected) const noexcept {
        LARGE_INTEGER size;
        if (handle_ == INVALID_HANDLE_VALUE || !GetFileSizeEx(handle_, &size) ||
            size.QuadPart <= 0 || size.QuadPart > (128ll << 20)) return false;
        Sha256 hash(algorithm);
        std::array<std::uint8_t, 128u << 10> bytes;
        for (auto remaining = size.QuadPart; remaining > 0;) {
            const auto wanted = static_cast<DWORD>(std::min(remaining, static_cast<LONGLONG>(bytes.size())));
            DWORD read = 0;
            if (!ReadFile(handle_, bytes.data(), wanted, &read, nullptr) || read != wanted) return false;
            hash.add(bytes.data(), read);
            remaining -= read;
        }
        Digest digest;
        return hash.finish(digest) && digest == expected;
    }
};

using ModulePath = std::array<wchar_t, 32768>;
constexpr DWORD kSiblingSearch = LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32;

bool is_module_at(HMODULE module, const wchar_t *expected) noexcept {
    if (!module) return false;
    ModulePath loaded;
    const auto length = GetModuleFileNameW(module, loaded.data(), static_cast<DWORD>(loaded.size()));
    return length && length < loaded.size() &&
        CompareStringOrdinal(loaded.data(), static_cast<int>(length), expected, -1, TRUE) == CSTR_EQUAL;
}

struct Vendor {
    DxcCreateInstanceProc create{};
    HRESULT error = E_FAIL;
    bool can_use_pack = false;
    const char *pack_status = "helper-path-unavailable";
};

Vendor open_vendor() noexcept {
    ModulePath compiler_path;
    auto *const self = reinterpret_cast<HMODULE>(&__ImageBase);
    const auto length = GetModuleFileNameW(self, compiler_path.data(), static_cast<DWORD>(compiler_path.size()));
    if (!length || length >= compiler_path.size()) return {};
    const std::wstring_view path(compiler_path.data(), length);
    const auto slash = path.find_last_of(L"\\/");
    constexpr wchar_t compiler_name[] = L"dxcompiler.dll";
    constexpr wchar_t validator_name[] = L"dxil.dll";
    if (slash == path.npos || slash + 1 + std::size(compiler_name) > compiler_path.size()) return {};
    const auto prefix = slash + 1;
    ModulePath validator_path;
    std::copy_n(compiler_path.data(), prefix, validator_path.data());
    std::ranges::copy(compiler_name, compiler_path.data() + prefix);
    std::ranges::copy(validator_name, validator_path.data() + prefix);

    // Keep the byte identity stable during the actual load. A no-match, missing
    // helper data, or a conflicting in-process validator disables only the pack.
    const ReadFileHandle compiler_file(compiler_path.data());
    const ReadFileHandle validator_file(validator_path.data());
    const Sha256Algorithm algorithm;
    const char *status = "empty-table";
    bool pinned_pair = false;
    if (!kBytecodes.empty()) {
        if (!compiler_file.matches(algorithm, kCompilerSha256)) status = "compiler-identity-mismatch";
        else if (!validator_file.matches(algorithm, kValidatorSha256)) status = "validator-identity-mismatch";
        else pinned_pair = true;
    }
    HMODULE compiler = LoadLibraryExW(compiler_path.data(), nullptr, kSiblingSearch);
    if (!compiler) return {nullptr, HRESULT_FROM_WIN32(GetLastError()), false, "compiler-load-failed"};
    if (!is_module_at(compiler, compiler_path.data())) {
        FreeLibrary(compiler);
        return {nullptr, HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND), false, "compiler-path-mismatch"};
    }
    const auto create = std::bit_cast<DxcCreateInstanceProc>(GetProcAddress(compiler, "DxcCreateInstance"));
    if (!create) {
        const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
        FreeLibrary(compiler);
        return {nullptr, error, false, "compiler-factory-unavailable"};
    }
    bool pack = false;
    if (pinned_pair) {
        const HMODULE existing = GetModuleHandleW(validator_name);
        if (existing && !is_module_at(existing, validator_path.data())) {
            status = "foreign-validator";
        } else {
            const auto validator = LoadLibraryExW(validator_path.data(), nullptr, kSiblingSearch);
            pack = is_module_at(validator, validator_path.data());
            if (validator && !pack) FreeLibrary(validator);
            status = pack ? "enabled" : "validator-load-failed";
        }
    }
    // Keep vendor modules mapped for the lifetime of any objects forwarded to
    // HAL, including raw vendor blobs that can outlive the helper's result.
    return {create, S_OK, pack, status};
}

struct Release {
    void operator()(IUnknown *p) const noexcept { p->Release(); }
};
template<class T> using Com = std::unique_ptr<T, Release>;

template<class T> Com<T> query(IUnknown *object) noexcept {
    void *out = nullptr;
    if (FAILED(object->QueryInterface(__uuidof(T), &out))) return {};
    return Com<T>(static_cast<T *>(out));
}

class Result final : public IDxcResult {
    std::atomic<ULONG> refs_{1};
    Com<IDxcBlobEncoding> object_;
    Com<IDxcBlobUtf8> errors_;
public:
    Result(Com<IDxcBlobEncoding> object, Com<IDxcBlobUtf8> errors) noexcept
        : object_(std::move(object)), errors_(std::move(errors)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) noexcept override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (id == __uuidof(IDxcResult)) *out = static_cast<IDxcResult *>(this);
        else if (id == __uuidof(IDxcOperationResult)) *out = static_cast<IDxcOperationResult *>(this);
        else if (id == __uuidof(IUnknown)) *out = static_cast<IUnknown *>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() noexcept override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() noexcept override {
        const auto refs = --refs_;
        if (!refs) delete this;
        return refs;
    }
    HRESULT STDMETHODCALLTYPE GetStatus(HRESULT *status) noexcept override {
        if (!status) return E_POINTER;
        *status = S_OK;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetResult(IDxcBlob **result) noexcept override {
        return GetOutput(DXC_OUT_OBJECT, __uuidof(IDxcBlob), reinterpret_cast<void **>(result), nullptr);
    }
    HRESULT STDMETHODCALLTYPE GetErrorBuffer(IDxcBlobEncoding **error) noexcept override {
        return GetOutput(DXC_OUT_ERRORS, __uuidof(IDxcBlobEncoding), reinterpret_cast<void **>(error), nullptr);
    }
    BOOL STDMETHODCALLTYPE HasOutput(DXC_OUT_KIND kind) noexcept override {
        return kind == DXC_OUT_OBJECT || kind == DXC_OUT_ERRORS;
    }
    HRESULT STDMETHODCALLTYPE GetOutput(DXC_OUT_KIND kind, REFIID id, void **out, IDxcBlobUtf16 **name) noexcept override {
        if (name) *name = nullptr;
        if (out) *out = nullptr;
        if (!HasOutput(kind)) return E_FAIL;
        if (!out) return name ? S_OK : E_POINTER;
        IUnknown *blob = kind == DXC_OUT_OBJECT ? static_cast<IUnknown *>(object_.get()) : errors_.get();
        return blob->QueryInterface(id, out);
    }
    UINT32 STDMETHODCALLTYPE GetNumOutputs() noexcept override { return 2; }
    DXC_OUT_KIND STDMETHODCALLTYPE GetOutputByIndex(UINT32 i) noexcept override {
        return i == 0 ? DXC_OUT_OBJECT : i == 1 ? DXC_OUT_ERRORS : DXC_OUT_NONE;
    }
    DXC_OUT_KIND STDMETHODCALLTYPE PrimaryOutput() noexcept override { return DXC_OUT_OBJECT; }
};

Result *make_result(IDxcUtils &utils, const Entry &entry) noexcept {
    IDxcBlobEncoding *raw_object = nullptr;
    const auto blob = entry.blob;
    const auto object_hr = utils.CreateBlob(blob.data(), static_cast<UINT32>(blob.size()), DXC_CP_ACP, &raw_object);
    Com<IDxcBlobEncoding> object(raw_object);
    if (FAILED(object_hr) || !object) return nullptr;

    constexpr char nul = '\0';
    IDxcBlobEncoding *raw_empty = nullptr;
    const auto empty_hr = utils.CreateBlob(&nul, 1, DXC_CP_UTF8, &raw_empty);
    Com<IDxcBlobEncoding> empty(raw_empty);
    if (FAILED(empty_hr) || !empty) return nullptr;
    IDxcBlobUtf8 *raw_errors = nullptr;
    const auto errors_hr = utils.GetBlobAsUtf8(empty.get(), &raw_errors);
    Com<IDxcBlobUtf8> errors(raw_errors);
    if (FAILED(errors_hr) || !errors || errors->GetStringLength() != 0) return nullptr;
    return new (std::nothrow) Result(std::move(object), std::move(errors));
}

// Expose the pinned HAL's compiler/version ABI with a single controlling
// IUnknown. Never return an interface on the vendor compiler directly: doing
// so would leak a second COM identity and let a round-trip QI bypass this path.
class Compiler final : public IDxcCompiler3, public IDxcVersionInfo2 {
    std::atomic<ULONG> refs_{1};
    Com<IDxcCompiler3> inner_;
    Com<IDxcVersionInfo> version_;
    Com<IDxcVersionInfo2> version2_;
    Com<IDxcUtils> utils_;
    Sha256Algorithm algorithm_;
public:
    Compiler(IDxcCompiler3 *inner, Com<IDxcUtils> utils) noexcept
        : inner_(inner), version_(query<IDxcVersionInfo>(inner)),
          version2_(query<IDxcVersionInfo2>(inner)), utils_(std::move(utils)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) noexcept override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (id == __uuidof(IUnknown)) *out = static_cast<IUnknown *>(static_cast<IDxcCompiler3 *>(this));
        else if (id == __uuidof(IDxcCompiler3)) *out = static_cast<IDxcCompiler3 *>(this);
        else if (id == __uuidof(IDxcVersionInfo) && version_) *out = static_cast<IDxcVersionInfo *>(this);
        else if (id == __uuidof(IDxcVersionInfo2) && version_ && version2_) *out = static_cast<IDxcVersionInfo2 *>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() noexcept override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() noexcept override {
        const auto refs = --refs_;
        if (!refs) delete this;
        return refs;
    }
    HRESULT STDMETHODCALLTYPE GetVersion(UINT32 *major, UINT32 *minor) noexcept override {
        return version_->GetVersion(major, minor);
    }
    HRESULT STDMETHODCALLTYPE GetFlags(UINT32 *flags) noexcept override { return version_->GetFlags(flags); }
    HRESULT STDMETHODCALLTYPE GetCommitInfo(UINT32 *count, char **hash) noexcept override {
        return version2_->GetCommitInfo(count, hash);
    }
    HRESULT STDMETHODCALLTYPE Compile(const DxcBuffer *input, LPCWSTR *args, UINT32 argc,
                                      IDxcIncludeHandler *include, REFIID id, void **out) noexcept override {
        Lookup lookup;
        if (out && !include && id == __uuidof(IDxcResult)) {
            lookup = find_bytecode(algorithm_, input, args, argc);
            if (lookup.entry) {
                if (auto *result = make_result(*utils_, *lookup.entry)) {
                    *out = static_cast<IDxcResult *>(result);
                    report_compile(lookup, 0);
                    return S_OK;
                }
                lookup.status = "result-unavailable";
            }
        } else {
            lookup.status = "ineligible-request";
        }
        const auto started = std::chrono::steady_clock::now();
        const auto hr = inner_->Compile(input, args, argc, include, id, out);
        report_compile(lookup, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE Disassemble(const DxcBuffer *input, REFIID id, void **out) noexcept override {
        return inner_->Disassemble(input, id, out);
    }
};
} // namespace
} // namespace at1::dxc_precompiled

extern "C" __declspec(dllexport) HRESULT __stdcall DxcCreateInstance(REFCLSID cls, REFIID id, LPVOID *out) {
    using namespace at1::dxc_precompiled;
    static const Vendor vendor = [] {
        const auto result = open_vendor();
        std::fprintf(stderr, "[at1-dxc-pack] status=%s entries=%zu\n", result.pack_status, kBytecodes.size());
        return result;
    }();
    if (!vendor.create) {
        if (out) *out = nullptr;
        return vendor.error;
    }
    const HRESULT result = vendor.create(cls, id, out);
    if (SUCCEEDED(result) && out && *out && vendor.can_use_pack &&
        cls == CLSID_DxcCompiler && id == __uuidof(IDxcCompiler3)) {
        void *raw_utils = nullptr;
        const auto hr = vendor.create(CLSID_DxcUtils, __uuidof(IDxcUtils), &raw_utils);
        Com<IDxcUtils> utils(static_cast<IDxcUtils *>(raw_utils));
        if (SUCCEEDED(hr) && utils) {
            auto *compiler = new (std::nothrow) Compiler(static_cast<IDxcCompiler3 *>(*out), std::move(utils));
            if (compiler) *out = static_cast<IDxcCompiler3 *>(compiler);
            else std::fprintf(stderr, "[at1-dxc-pack] compiler-wrapper=allocation-failed\n");
        } else {
            std::fprintf(stderr, "[at1-dxc-pack] compiler-wrapper=utils-unavailable\n");
        }
    }
    return result;
}
