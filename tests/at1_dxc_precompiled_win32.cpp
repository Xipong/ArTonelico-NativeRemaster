// Windows console fixture: real DXC COM and the real private helper; no GPU.
#define NOMINMAX
#include <windows.h>
#include <ole2.h>
#include <dxcapi.h>

#include <array>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {
void ensure(bool ok, const char *why) {
    if (!ok) {
        std::fprintf(stderr, "%s\n", why);
        std::exit(1);
    }
}
struct Release {
    void operator()(IUnknown *p) const { p->Release(); }
};
template<class T> using Com = std::unique_ptr<T, Release>;

template<class T> Com<T> query(IUnknown *object) {
    void *p = nullptr;
    const auto hr = object->QueryInterface(__uuidof(T), &p);
    ensure(SUCCEEDED(hr) && p, "required QueryInterface missing");
    return Com<T>(static_cast<T *>(p));
}

template<class T> Com<T> create(DxcCreateInstanceProc factory, REFCLSID cls) {
    void *p = nullptr;
    const auto hr = factory(cls, __uuidof(T), &p);
    ensure(SUCCEEDED(hr) && p, "DxcCreateInstance failed");
    return Com<T>(static_cast<T *>(p));
}

DxcCreateInstanceProc load(const std::filesystem::path &path) {
    const HMODULE lib = LoadLibraryExW(path.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!lib) std::fprintf(stderr, "LoadLibraryExW error %lu\n", GetLastError());
    ensure(lib, "could not load fixture DLL");
    const auto proc = std::bit_cast<DxcCreateInstanceProc>(GetProcAddress(lib, "DxcCreateInstance"));
    ensure(proc, "missing DxcCreateInstance export");
    return proc;
}

constexpr std::array<LPCWSTR, 8> args{L"-E", L"main", L"-T", L"cs_6_7", L"-HV", L"2018", L"-no-warnings", L"-Ges"};
constexpr std::array<LPCWSTR, 9> f16_args{L"-E", L"main", L"-T", L"cs_6_7", L"-HV", L"2018", L"-no-warnings", L"-Ges",
                                         L"-enable-16bit-types"};
constexpr std::array<LPCWSTR, 9> named_args{L"\u30a2\u30eb\u30c8.hlsl", L"-E", L"main", L"-T", L"cs_6_7", L"-HV", L"2018",
                                           L"-no-warnings", L"-Ges"};

std::string read(const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::binary);
    ensure(bool(in), "fixture input unavailable");
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

template<class T, std::size_t N>
Com<T> compile(IDxcCompiler3 &compiler, std::string_view source, std::array<LPCWSTR, N> words,
               IDxcIncludeHandler *include = nullptr, UINT32 encoding = DXC_CP_UTF8) {
    const DxcBuffer buffer{source.data(), source.size(), encoding};
    void *p = nullptr;
    const auto hr = compiler.Compile(&buffer, words.data(), static_cast<UINT32>(words.size()), include, __uuidof(T), &p);
    ensure(SUCCEEDED(hr) && p, "Compile returned no result");
    return Com<T>(static_cast<T *>(p));
}

template<class T>
Com<T> output(IDxcResult &result, DXC_OUT_KIND kind) {
    void *p = nullptr;
    IDxcBlobUtf16 *name = nullptr;
    const auto hr = result.GetOutput(kind, __uuidof(T), &p, &name);
    Com<IDxcBlobUtf16> owned_name(name);
    ensure(SUCCEEDED(hr) && p, "GetOutput returned no blob");
    return Com<T>(static_cast<T *>(p));
}

HRESULT status(IDxcResult &result) {
    HRESULT hr = E_FAIL;
    ensure(SUCCEEDED(result.GetStatus(&hr)), "GetStatus failed");
    return hr;
}

std::string_view bytes(IDxcBlob &blob) {
    return {static_cast<const char *>(blob.GetBufferPointer()), blob.GetBufferSize()};
}
std::string_view errors(IDxcBlobUtf8 &blob) {
    return {blob.GetStringPointer(), blob.GetStringLength()};
}

void seed(IDxcCompiler3 &vendor, const std::filesystem::path &root,
          std::string_view a, std::string_view b) {
    auto save = [&](std::wstring_view name, auto words, std::string_view source) {
        auto result = compile<IDxcResult>(vendor, source, words);
        auto diagnostic = output<IDxcBlobUtf8>(*result, DXC_OUT_ERRORS);
        if (FAILED(status(*result)) || !errors(*diagnostic).empty()) {
            std::fprintf(stderr, "seed %ls HRESULT=%08lx (%.*s)\n", name.data(),
                         static_cast<unsigned long>(status(*result)), static_cast<int>(diagnostic->GetStringLength()),
                         diagnostic->GetStringPointer());
            ensure(false, "fixture seed needs successful clean output");
        }
        auto object = output<IDxcBlob>(*result, DXC_OUT_OBJECT);
        const auto data = bytes(*object);
        std::ofstream out(root / name, std::ios::binary);
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        out.close();
        ensure(bool(out), "fixture could not write generated shader");
    };
    save(L"a.dxil", args, a);
    save(L"b.dxil", args, b);
    save(L"a-f16.dxil", f16_args, a);
}

void compiler_identity(IDxcCompiler3 &helper, IDxcCompiler3 &vendor) {
    auto expected = query<IDxcVersionInfo>(&vendor);
    auto version = query<IDxcVersionInfo>(&helper);
    UINT32 major = 0, minor = 0, flags = 0, expected_major = 0, expected_minor = 0, expected_flags = 0;
    ensure(SUCCEEDED(version->GetVersion(&major, &minor)) && SUCCEEDED(version->GetFlags(&flags)) &&
           SUCCEEDED(expected->GetVersion(&expected_major, &expected_minor)) && SUCCEEDED(expected->GetFlags(&expected_flags)) &&
           major == expected_major && minor == expected_minor && flags == expected_flags, "version metadata differs from vendor");
    ensure(query<IUnknown>(&helper).get() == query<IUnknown>(version.get()).get(), "controlling IUnknown split");
    ensure(query<IDxcCompiler3>(version.get()).get() == &helper, "version QI bypassed helper");
    auto version2 = query<IDxcVersionInfo2>(&helper);
    ensure(query<IUnknown>(&helper).get() == query<IUnknown>(version2.get()).get(), "version2 IUnknown split");
    auto expected2 = query<IDxcVersionInfo2>(&vendor);
    UINT32 count = 0, expected_count = 0;
    char *hash = nullptr, *expected_hash = nullptr;
    ensure(SUCCEEDED(version2->GetCommitInfo(&count, &hash)) &&
           SUCCEEDED(expected2->GetCommitInfo(&expected_count, &expected_hash)) &&
           count == expected_count && hash && expected_hash && std::strcmp(hash, expected_hash) == 0,
           "version commit metadata differs from vendor");
    CoTaskMemFree(hash);
    CoTaskMemFree(expected_hash);
}

void compare(IDxcResult &observed, IDxcResult &baseline, bool hit) {
    ensure(status(observed) == status(baseline), "status differs from vendor");
    ensure(errors(*output<IDxcBlobUtf8>(observed, DXC_OUT_ERRORS)) ==
           errors(*output<IDxcBlobUtf8>(baseline, DXC_OUT_ERRORS)), "errors differ from vendor");
    if (FAILED(status(observed))) return;
    auto object = output<IDxcBlob>(observed, DXC_OUT_OBJECT);
    ensure(bytes(*object) == bytes(*output<IDxcBlob>(baseline, DXC_OUT_OBJECT)), "DXIL bytes differ from vendor");
    // DXC includes its shader hash as a third output; only the private HAL
    // adapter exposes exactly two. This is the independent hit/miss observer.
    ensure(baseline.HasOutput(DXC_OUT_SHADER_HASH) && observed.HasOutput(DXC_OUT_SHADER_HASH) == !hit,
           "wrong compile path (vendor shader hash output)");
    if (!hit) return;
    auto operation = query<IDxcOperationResult>(&observed);
    ensure(query<IUnknown>(&observed).get() == query<IUnknown>(operation.get()).get() &&
           query<IDxcResult>(operation.get()).get() == &observed, "result IUnknown split");
    IDxcBlob *legacy_object = nullptr;
    ensure(SUCCEEDED(operation->GetResult(&legacy_object)) && legacy_object, "GetResult failed");
    Com<IDxcBlob> legacy(legacy_object);
    ensure(bytes(*object) == bytes(*legacy) && observed.GetNumOutputs() == 2 &&
           observed.GetOutputByIndex(0) == DXC_OUT_OBJECT && observed.GetOutputByIndex(1) == DXC_OUT_ERRORS &&
           observed.GetOutputByIndex(2) == DXC_OUT_NONE && observed.PrimaryOutput() == DXC_OUT_OBJECT,
           "cached result output contract");
    IDxcBlobEncoding *legacy_error = nullptr;
    ensure(SUCCEEDED(operation->GetErrorBuffer(&legacy_error)) && legacy_error, "GetErrorBuffer failed");
    Com<IDxcBlobEncoding> owned_error(legacy_error);
    ensure(errors(*query<IDxcBlobUtf8>(owned_error.get())).empty(), "legacy error was not empty UTF-8");
    void *unrelated = object.get();
    ensure(observed.QueryInterface(__uuidof(IDxcCompiler3), &unrelated) == E_NOINTERFACE && !unrelated,
           "result accepted unrelated interface");
}

void exercise(DxcCreateInstanceProc helper_factory, IDxcCompiler3 &vendor, DxcCreateInstanceProc vendor_factory,
              std::string_view a, std::string_view b, bool pack) {
    auto helper = create<IDxcCompiler3>(helper_factory, CLSID_DxcCompiler);
    compiler_identity(*helper, vendor);
    auto run = [&](auto words, std::string_view source, bool hit, IDxcIncludeHandler *include = nullptr,
                   UINT32 encoding = DXC_CP_UTF8) {
        auto baseline = compile<IDxcResult>(vendor, source, words, include, encoding);
        auto observed = compile<IDxcResult>(*helper, source, words, include, encoding);
        compare(*observed, *baseline, hit);
    };
    run(args, a, pack);
    run(f16_args, a, pack);
    if (!pack) return;
    run(named_args, a, false); // exact fixture key exists, but DXC tries to read the positional filename
    run(args, b, false);       // matching key, wrong payload SHA-256
    run(args, std::string(a) + '\n', false); // source bytes are exact
    run(args, a, false, nullptr, DXC_CP_ACP);
    auto reordered = args;
    std::swap(reordered[6], reordered[7]);
    run(reordered, a, false);
    reordered = args;
    reordered[3] = L"cs_6_8"; // all args still match supported shape, but not the digest
    run(reordered, a, false);
    run(args, "not a shader", false);
    auto vendor_utils = create<IDxcUtils>(vendor_factory, CLSID_DxcUtils);
    auto helper_utils = create<IDxcUtils>(helper_factory, CLSID_DxcUtils);
    ensure(helper_utils.get() != nullptr, "other factory class not forwarded");
    IDxcIncludeHandler *include = nullptr;
    ensure(SUCCEEDED(vendor_utils->CreateDefaultIncludeHandler(&include)) && include, "fixture include handler unavailable");
    Com<IDxcIncludeHandler> owned_include(include);
    run(args, a, false, owned_include.get());
    auto legacy = compile<IDxcOperationResult>(*helper, a, args);
    auto extended = query<IDxcResult>(legacy.get());
    ensure(extended->HasOutput(DXC_OUT_SHADER_HASH), "non-HAL result IID did not forward");
    auto result = compile<IDxcResult>(*helper, a, args);
    auto object = output<IDxcBlob>(*result, DXC_OUT_OBJECT);
    result.reset();
    const auto data = bytes(*object);
    DxcBuffer buffer{data.data(), data.size(), DXC_CP_ACP};
    void *assembly = nullptr;
    ensure(SUCCEEDED(helper->Disassemble(&buffer, __uuidof(IDxcResult), &assembly)) && assembly, "Disassemble failed");
    Com<IDxcResult> disassembled(static_cast<IDxcResult *>(assembly));
    ensure(SUCCEEDED(status(*disassembled)) &&
           !errors(*output<IDxcBlobUtf8>(*disassembled, DXC_OUT_DISASSEMBLY)).empty(), "disassembly output missing");
}
} // namespace

int wmain(int argc, wchar_t **argv) {
    ensure(argc == 3, "usage: probe <seed|enable|disable|foreign> <absolute fixture directory>");
    const std::wstring_view action(argv[1]);
    const std::filesystem::path root(argv[2]);
    if (action == L"foreign")
        ensure(LoadLibraryExW((root / L"foreign" / L"dxil.dll").c_str(), nullptr,
                             LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32), "foreign validator not loaded");
    const auto vendor_factory = load(root / L"dxcompiler.dll");
    auto vendor = create<IDxcCompiler3>(vendor_factory, CLSID_DxcCompiler);
    const auto a = read(root / L"a.hlsl");
    const auto b = read(root / L"b.hlsl");
    if (action == L"seed") seed(*vendor, root, a, b);
    else exercise(load(root / L"at1-dxc-precompiled.dll"), *vendor, vendor_factory, a, b, action == L"enable");
    return 0;
}
