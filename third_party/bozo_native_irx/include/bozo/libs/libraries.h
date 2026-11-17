// SPDX-License-Identifier: MIT
// Narrow, owned AT1 qualification-host boundary; not Bozo's full SDK Libraries.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <span>
#include <stdexcept>
namespace bozo::libs {
class RamView {
    std::span<uint8_t> bytes_;
public:
    explicit RamView(std::span<uint8_t> bytes):bytes_(bytes) {
        if (!bytes.data() || bytes.empty() || bytes.size()>0x2000000u) throw std::invalid_argument("invalid EE RAM span");
    }
    uint8_t* ram() const {return bytes_.data();}
    uint8_t* hostPointer(uint32_t address,uint32_t size) const {
        // Physical, KSEG0/KSEG1, and the EE's uncached RAM aliases only.
        const uint32_t segment=address & 0xe0000000u;
        if (segment!=0 && segment!=0x20000000u && segment!=0x80000000u && segment!=0xa0000000u) return nullptr;
        const uint32_t offset=address & 0x1fffffffu;
        if (offset>bytes_.size() || size>bytes_.size()-offset) return nullptr;
        return bytes_.data()+offset;
    }
};
struct RuntimeView { RamView memory; explicit RuntimeView(std::span<uint8_t> bytes):memory(bytes){} };
class DispatcherView {
    RuntimeView runtime_;
public:
    explicit DispatcherView(std::span<uint8_t> bytes):runtime_(bytes){}
    RuntimeView& runtime(){return runtime_;}
};
class Guest {
    RamView memory_;
public:
    explicit Guest(std::span<uint8_t> bytes):memory_(bytes){}
    Guest(uint8_t* bytes,uint32_t size):Guest(std::span<uint8_t>(bytes,size)){}
    const uint8_t* in(uint32_t address,uint32_t bytes) const {
        auto* p=memory_.hostPointer(address,bytes);
        if(!p)throw std::out_of_range("native CRI EE read outside RAM");
        return p;
    }
    void write(uint32_t address,const void* source,uint32_t bytes) {
        auto* p=memory_.hostPointer(address,bytes);
        if(!p || (bytes && !source))throw std::out_of_range("native CRI EE write outside RAM");
        if(bytes)std::memmove(p,source,bytes);
    }
};
class Heap {
    std::map<uint32_t,uint32_t> free_,used_;
    uint32_t end_=0;
public:
    void reset(uint32_t start,uint32_t end);
    uint32_t allocate(uint32_t bytes);
    bool release(uint32_t address);
    bool contains(uint32_t address,uint32_t bytes) const;
    uint32_t largestFree() const;
    uint32_t totalFree() const;
};
struct NativeRpcRequest {uint32_t command,send,sendBytes,receive,receiveBytes;};
class Libraries;
struct SifState {
    using RpcHandler=std::function<void(Libraries&,Guest&,const NativeRpcRequest&)>;
    using EeRpcHandler=std::function<void(uint32_t,std::span<const uint8_t>,std::span<uint8_t>)>;
    std::map<uint32_t,RpcHandler> servers;
    std::map<uint32_t,uint32_t> bound;
    std::map<uint32_t,EeRpcHandler> eeServers;
    std::function<uint32_t(uint32_t,std::span<const uint8_t>,uint32_t,std::span<const uint8_t>)> receiveCommand;
};
class Libraries {
    DispatcherView dispatcher_;
public:
    explicit Libraries(std::span<uint8_t> ram):dispatcher_(ram){}
    Libraries(uint8_t* bytes,uint32_t size):Libraries(std::span<uint8_t>(bytes,size)){}
    Libraries(const Libraries&)=delete;
    Libraries& operator=(const Libraries&)=delete;
    bool printOutput=false;
    uint64_t eeCycles=0;
    SifState sif;
    uint64_t now(Guest&) const {return eeCycles;}
    void setEeCycle(uint64_t cycle){if(cycle<eeCycles)throw std::invalid_argument("EE clock regressed; reset first");eeCycles=cycle;}
    void resetClock(){eeCycles=0;}
    DispatcherView* dispatcher(){return &dispatcher_;}
};
}
