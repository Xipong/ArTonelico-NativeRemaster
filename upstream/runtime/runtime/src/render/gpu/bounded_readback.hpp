#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
namespace ps2::renderer::bounded_readback {
// Output can contain a prefix on I/O failure; never consume it on false.
template<class Read>
bool copy(std::uint64_t source_bytes,std::uint64_t staging_bytes,
          std::uint64_t bytes,void*out,Read&&read){
    if(!out||!bytes||bytes%4||bytes>source_bytes||bytes>std::numeric_limits<std::size_t>::max())return false;
    const auto capacity=staging_bytes&~std::uint64_t(3);
    if(!capacity)return false;
    auto *destination=static_cast<unsigned char*>(out);
    for(std::uint64_t offset=0;offset<bytes;){
        const auto count=std::min(capacity,bytes-offset);
        if(!read(offset,count,destination+static_cast<std::size_t>(offset)))return false;
        offset+=count;
    }
    return true;
}
}
