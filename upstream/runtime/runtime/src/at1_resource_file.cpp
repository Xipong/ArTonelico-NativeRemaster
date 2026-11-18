#include "at1_resource_file.hpp"
#include "at1_resource_package.hpp"
#include <algorithm>
#include <fstream>
#include <span>
#include <stdexcept>
#include <string>

namespace ps2::at1_native_resources {
namespace {
std::uint32_t u32(std::span<const std::uint8_t> b, std::size_t p) {
    if(p>b.size() || b.size()-p<4) throw std::runtime_error("AT1RES integer bounds");
    return b[p] | (std::uint32_t(b[p+1])<<8) | (std::uint32_t(b[p+2])<<16) | (std::uint32_t(b[p+3])<<24);
}
void directory_member(const std::filesystem::path &path, std::span<std::uint8_t> out) {
    // Names are fixed by this reader, never taken from untrusted index strings.
    // These checks are not an atomic filesystem snapshot. Full reconstructed
    // bytes still require the independent compiled PackageBinding admission.
    if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(path)))
        throw std::runtime_error("AT1RES directory member missing/not regular");
    std::ifstream f(path,std::ios::binary|std::ios::ate);
    if (!f || f.tellg()!=std::streampos(out.size()))
        throw std::runtime_error("AT1RES directory member size");
    f.seekg(0);
    if (!f.read(reinterpret_cast<char*>(out.data()),std::streamsize(out.size())) || f.peek()!=EOF)
        throw std::runtime_error("AT1RES directory short/changed read");
}
std::filesystem::path logical_member(std::filesystem::path path, std::span<const std::uint8_t> field) {
    const auto end=std::find(field.begin(),field.end(),0);
    std::string_view name(reinterpret_cast<const char*>(field.data()),end-field.begin());
    if (end==field.end() || !name.ends_with(".tm2"))
        throw std::runtime_error("AT1RES loose member suffix");
    for (;;) {
        const auto slash=name.find('/');
        const auto part=name.substr(0,slash);
        if (part.empty() || part.front()=='.' || part.back()=='.' ||
            part.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-")!=part.npos)
            throw std::runtime_error("AT1RES unsafe loose member path");
        path/=part;
        if (slash==name.npos) return path;
        if (!std::filesystem::is_directory(std::filesystem::symlink_status(path)))
            throw std::runtime_error("AT1RES loose member directory missing/not regular");
        name.remove_prefix(slash+1);
    }
}
std::vector<std::uint8_t> directory_package(const std::filesystem::path &path,
                                         const PackageBinding &binding, std::string_view index_digest={}) {
    if (std::filesystem::is_symlink(std::filesystem::symlink_status(path)))
        throw std::runtime_error("AT1RES directory symlink refused");
    constexpr std::uint32_t header_bytes=128, row_bytes=224;
    const std::uint64_t index_bytes=header_bytes+std::uint64_t(binding.asset_count)*row_bytes;
    if (!binding.asset_count || binding.asset_count>kMaximumResourceCount || index_bytes>binding.blob_bytes)
        throw std::runtime_error("AT1RES directory index bounds");
    std::vector<std::uint8_t> bytes(binding.blob_bytes);
    const auto index=std::span(bytes).first(std::size_t(index_bytes));
    directory_member(path/"index.at1res",index);
    if (!index_digest.empty() && package_sha256(index)!=index_digest)
        throw std::runtime_error("AT1RES loose index binding");
    if (u32(bytes,12)!=binding.asset_count || u32(bytes,24)!=index_bytes)
        throw std::runtime_error("AT1RES directory index geometry");
    std::uint32_t end=std::uint32_t(index_bytes);
    for (std::uint32_t i=0;i<binding.asset_count;++i) {
        const auto row=header_bytes+i*row_bytes;
        const auto size=u32(bytes,row+140), offset=u32(bytes,row+144);
        if (offset!=end || size<16 || size>kMaximumAssetBytes ||
            offset>bytes.size() || size>bytes.size()-offset)
            throw std::runtime_error("AT1RES directory payload bounds");
        if (index_digest.empty()) {
            const auto ordinal=std::to_string(i);
            const auto name=std::string(8-ordinal.size(),'0')+ordinal+".bin";
            directory_member(path/name,std::span(bytes).subspan(offset,size));
        } else {
            directory_member(logical_member(path,index.subspan(row+64,64)),std::span(bytes).subspan(offset,size));
        }
        end+=size;
    }
    if (end!=bytes.size()) throw std::runtime_error("AT1RES directory payload end");
    return bytes;
}
}
std::vector<std::uint8_t> read_package_file(const std::filesystem::path &path,
                                         const PackageBinding &binding) {
    if (binding.blob_bytes<128 || binding.blob_bytes>kMaximumResourceBytes) {
        throw std::runtime_error("AT1RES manifest size limit");
    }
    std::vector<std::uint8_t> b;
    std::error_code status_error;
    if (std::filesystem::is_directory(path,status_error)) b=directory_package(path,binding);
    else {
        std::ifstream f(path,std::ios::binary|std::ios::ate);
        if(!f || f.tellg()!=std::streampos(binding.blob_bytes)) throw std::runtime_error("AT1RES missing optional file/size");
        b.resize(binding.blob_bytes); f.seekg(0);
        if(!f.read(reinterpret_cast<char*>(b.data()),b.size()) || f.peek()!=EOF) throw std::runtime_error("AT1RES short/changed read");
    }
    return b;
}
std::vector<std::uint8_t> read_loose_package_file(const std::filesystem::path &path,
                                                const PackageBinding &binding, std::string_view index_sha256) {
    if (binding.blob_bytes<128 || binding.blob_bytes>(2u<<20) || index_sha256.size()!=64)
        throw std::runtime_error("AT1RES loose manifest bounds");
    return directory_package(path,binding,index_sha256);
}
}
