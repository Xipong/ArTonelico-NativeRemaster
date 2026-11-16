#include "native_cri_session.hpp"
#include <stdexcept>
#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <initializer_list>
#include <utility>

namespace ps2::iop::native_cri {
namespace {
std::uint64_t image_fingerprint(const bozo::native::irx::Image &image) {
    std::uint64_t value=0xcbf29ce484222325ull;
    for(auto byte:image.bytes) value=(value^byte)*0x100000001b3ull;
    return value;
}
std::uint64_t import_fingerprint(const bozo::native::irx::Image &image) {
    auto imports=image.imports;
    std::sort(imports.begin(),imports.end(),[](const auto&a,const auto&b){return a.address<b.address;});
    std::uint64_t value=0xcbf29ce484222325ull;
    const auto add=[&](std::uint8_t byte){value=(value^byte)*0x100000001b3ull;};
    for(const auto &entry:imports) {
        for(auto word:{entry.address,entry.ordinal}) for(unsigned n=0;n<4;++n)add(std::uint8_t(word>>(8*n)));
        for(unsigned char byte:entry.library)add(byte);
        add(0);
    }
    return value;
}
}

struct Session::Impl {
    std::span<std::uint8_t> ram;
    Clock clock;
    bozo::libs::Libraries services;
    std::unique_ptr<bozo::native::irx::CompiledLibraries> host;
    bool started = false, failed = false, outputs = false;
    struct OwnedTransport { std::uint32_t slot, ee, native, bytes, record; };
    std::map<std::uint64_t, OwnedTransport> transports;
    std::uint64_t nextTransport = 1;
    std::uint32_t monoPool=0;
    struct MonoSource {
        SourceState state=SourceState::Idle;
        std::uint32_t buffer=0,capacity=0,queue=0,stream=0,transportBuffer=0,transportRecord=0;
        std::uint32_t statusEe=0,sequence=0,expectedAck=0;
        bool stopRequested=false;
    } mono;
    static std::uint32_t word(const std::uint8_t *p) {
        return std::uint32_t(p[0])|(std::uint32_t(p[1])<<8)|(std::uint32_t(p[2])<<16)|(std::uint32_t(p[3])<<24);
    }
    static void put(std::uint8_t *p,std::uint32_t value) {
        for(unsigned b=0;b<4;++b)p[b]=std::uint8_t(value>>(b*8));
    }
    std::array<std::uint32_t,2> source_rpc(std::uint32_t command,std::initializer_list<std::uint32_t> words,std::uint32_t replyWords=0) {
        if(words.size()>4 || replyWords>2)throw std::invalid_argument("native source RPC geometry");
        std::array<std::uint8_t,16> local{};
        unsigned offset=0;for(auto value:words){put(local.data()+offset,value);offset+=4;}
        bozo::libs::Guest guest(local.data(),local.size());services.setEeCycle(clock());
        services.sif.servers.at(Session::server_id)(services,guest,{command,0,offset,0,replyWords*4});
        return {word(local.data()),word(local.data()+4)};
    }
    void publish_source(bool stop) {
        if(mono.sequence>0x7ffffffcu)throw std::runtime_error("native source sequence exhausted");
        auto packet=host->allocatedBuffer(mono.transportBuffer,2176);
        std::fill(packet.begin(),packet.begin()+2112,0);
        put(packet.data(),1);put(packet.data()+16,stop?1u:0u);put(packet.data()+20,mono.stream);
        mono.expectedAck=mono.sequence+2;
        put(packet.data()+2172,mono.sequence+1); // publish last, only at a host safe point
        mono.state=stop?SourceState::AwaitingStop:SourceState::AwaitingStart;
    }
    void source_after_advance() {
        if(mono.state!=SourceState::AwaitingStart && mono.state!=SourceState::AwaitingStop)return;
        const auto ack=word(ram.data()+mono.statusEe+2172);
        if(ack<mono.expectedAck)return;
        if(ack!=mono.expectedAck)throw std::runtime_error("native source transport acknowledgement drift");
        mono.sequence=ack;
        if(mono.state==SourceState::AwaitingStart) {
            mono.state=SourceState::Playing;
            if(mono.stopRequested)publish_source(true);
            return;
        }
        source_rpc(0x409,{mono.stream});source_rpc(0x423,{mono.queue});source_rpc(3,{mono.transportRecord});
        if(!host->freeBuffer(mono.buffer) || !host->freeBuffer(mono.transportBuffer))
            throw std::runtime_error("native source storage ownership lost");
        mono=MonoSource{};
    }

    std::uint32_t rpc_words(std::uint32_t command, std::span<const std::uint32_t> words, bool reply) {
        if(words.size()>4)throw std::invalid_argument("native CRI internal RPC exceeds bounded request");
        std::array<std::uint8_t,16> local{};
        for(std::size_t i=0;i<words.size();++i)
            for(unsigned b=0;b<4;++b)local[i*4+b]=std::uint8_t(words[i]>>(b*8));
        bozo::libs::Guest guest(local.data(),local.size());
        services.setEeCycle(clock());
        const bozo::libs::NativeRpcRequest request{command,0,static_cast<std::uint32_t>(words.size()*4),0,reply?4u:0u};
        services.sif.servers.at(Session::server_id)(services,guest,request);
        return std::uint32_t(local[0])|(std::uint32_t(local[1])<<8)|(std::uint32_t(local[2])<<16)|(std::uint32_t(local[3])<<24);
    }
    Impl(std::span<std::uint8_t> memory, Clock now)
        : ram(memory), clock(std::move(now)), services(memory.data(), static_cast<std::uint32_t>(memory.size())) {
        if (memory.size() != (32u << 20) || !clock) throw std::invalid_argument("native CRI needs bounded EE RAM and an explicit clock");
        services.printOutput = false;
        host = std::make_unique<bozo::native::irx::CompiledLibraries>(services, 0x120000u);
    }
};
Session::Session(std::span<std::uint8_t> ram, Clock clock) : impl_(std::make_unique<Impl>(ram,std::move(clock))) {}
Session::~Session() = default;
bool Session::ready() const { return impl_->started && !impl_->failed; }
std::uint64_t Session::native_calls() const { return impl_->host->nativeCalls(); }
void Session::start(bozo::native::irx::Image image) {
    if (impl_->started || impl_->failed) throw std::logic_error("native CRI session must be reset before start");
    if (image.name != "cri_adxi.irx;1" || image.hash != 0x16db41d604cb7475ull ||
        image.base != 0x100000u || image.bytes.size() != 0x16200u ||
        image.entry != 0x10057cu || image.gp != 0x1157c0u || image.nativeLibsd || !image.exports.empty() ||
        image.imports.size() != 44 || image_fingerprint(image) != 0xb83b8e73ad5e44cdull ||
        import_fingerprint(image) != 0xd3965e01266ddfbfull)
        throw std::invalid_argument("unqualified native CRI image");
    try {
        impl_->services.setEeCycle(impl_->clock());
        impl_->host->advanceTo(impl_->services.eeCycles);
        const auto name = image.name;
        impl_->host->addImage(std::move(image));
        const auto result = impl_->host->startImage(name);
        if (result < 0 || !impl_->services.sif.servers.contains(server_id))
            throw std::runtime_error("native CRI startup did not publish its control RPC");
        impl_->started = true;
    } catch (...) { impl_->failed = true; throw; }
}
bool Session::control(std::uint32_t method,std::uint32_t args,std::uint32_t bytes,
                      std::uint32_t result,std::uint32_t result_bytes) {
    if (!ready()) throw std::logic_error("native CRI control session is not ready");
    // Qualified control-only boundary. Never admit streaming commands or fabricate
    // their replies while PCM ownership/save-state remain with the original path.
    if (method > 1 || bytes > 16 || result_bytes > bytes)
        throw std::invalid_argument("unqualified native CRI control request");
    bozo::libs::Guest guest(impl_->ram.data(), static_cast<std::uint32_t>(impl_->ram.size()));
    guest.in(args,bytes); guest.in(result,result_bytes); // preflight both before host mutation
    try {
        impl_->services.setEeCycle(impl_->clock());
        const bozo::libs::NativeRpcRequest request{method,args,bytes,result,result_bytes};
        impl_->services.sif.servers.at(server_id)(impl_->services,guest,request);
        return true; // actual synchronous return; SIF owns its normal reply scheduling
    } catch (...) { impl_->failed = true; throw; }
}
ps2::sif::HleServer Session::control_handler() {
    if (!ready()) throw std::logic_error("native CRI control session is not ready");
    const std::weak_ptr<Session> weak = shared_from_this();
    const auto generation = generation_;
    return [weak,generation](auto method,auto args,auto bytes,auto result,auto result_bytes) {
        const auto self = weak.lock();
        if (!self || self->generation_ != generation) throw std::runtime_error("native CRI session has expired");
        return self->control(method,args,bytes,result,result_bytes);
    };
}
std::size_t Session::transport_count() const { return impl_->transports.size(); }
Session::Transport Session::open_transport(std::uint32_t slot,std::uint32_t ee_buffer,std::uint32_t bytes) {
    if(!ready())throw std::logic_error("native CRI transport session is not ready");
    const auto owner=weak_from_this();
    if(owner.expired())throw std::logic_error("native CRI transport requires shared session ownership");
    // Only callback-free slot15 is qualified. Slots0/1/2 have real command consumers.
    if(impl_->mono.state!=SourceState::Idle)throw std::logic_error("native source owns the transport lease");
    if(slot!=15 || (ee_buffer&63u) || bytes<64 || (bytes&63u) || bytes>0x60000u)
        throw std::invalid_argument("invalid native CRI shared-buffer geometry");
    bozo::libs::Guest guest(impl_->ram.data(),static_cast<std::uint32_t>(impl_->ram.size()));
    guest.in(ee_buffer,bytes);
    const auto ee=ee_buffer&0x1fffffffu;
    for(const auto &[id,owned]:impl_->transports) {
        (void)id;
        if(owned.slot==slot || (std::uint64_t(ee)<std::uint64_t(owned.ee)+owned.bytes &&
                               std::uint64_t(owned.ee)<std::uint64_t(ee)+bytes))
            throw std::invalid_argument("native CRI transport slot or EE span already owned");
    }
    const auto native=impl_->host->allocateBuffer(bytes);
    if(!native)throw std::runtime_error("native CRI transport heap exhausted");
    if(native&31u) {impl_->host->freeBuffer(native);throw std::runtime_error("native CRI transport allocation alignment");}
    const std::array<std::uint32_t,4> request{slot,ee_buffer,native,bytes};
    std::uint32_t record=0;
    try {record=impl_->rpc_words(2,request,true);}
    catch(...) {impl_->failed=true;throw;} // Keep potentially live storage until reset after partial execution.
    if(!record) {impl_->host->freeBuffer(native);throw std::runtime_error("native CRI transport slot refused");}
    if(record!=0x10e290u+68u*slot) {impl_->failed=true;throw std::runtime_error("native CRI transport record mismatch");}
    const auto serial=impl_->nextTransport++;
    try {impl_->transports.emplace(serial,Impl::OwnedTransport{slot,ee,native,bytes,record});}
    catch(...) {impl_->failed=true;throw;}
    return {owner,generation_,serial,bytes-64};
}
bool Session::close_transport(Transport transport) {
    if(transport.owner_.lock().get()!=this || transport.generation_!=generation_)return false;
    const auto found=impl_->transports.find(transport.serial_);
    if(found==impl_->transports.end())return false;
    if(!ready())throw std::logic_error("native CRI transport session requires reset");
    const auto owned=found->second;
    const std::array<std::uint32_t,1> request{owned.record};
    try {impl_->rpc_words(3,request,false);}
    catch(...) {impl_->failed=true;throw;}
    if(!impl_->host->freeBuffer(owned.native)) {impl_->failed=true;throw std::runtime_error("native CRI transport allocation lost");}
    impl_->transports.erase(found);
    return true;
}
void Session::initialize_outputs_48k() {
    if(!ready() || impl_->outputs)throw std::logic_error("native CRI output initialization state");
    const std::array<std::uint32_t,1> request{48000u};
    try {impl_->rpc_words(0x40c,request,true);impl_->outputs=true;}
    catch(...) {impl_->failed=true;throw;}
}
void Session::start_output(std::uint32_t channel) {
    if(!ready() || !impl_->outputs)throw std::logic_error("native CRI outputs are not initialized");
    if(channel>=2)throw std::invalid_argument("native CRI output index");
    const std::array<std::uint32_t,1> request{channel};
    try {impl_->rpc_words(0x410,request,false);}
    catch(...) {impl_->failed=true;throw;}
}
void Session::stop_output(std::uint32_t channel) {
    if(!ready() || !impl_->outputs)throw std::logic_error("native CRI outputs are not initialized");
    if(channel>=2)throw std::invalid_argument("native CRI output index");
    const std::array<std::uint32_t,1> request{channel};
    try {impl_->rpc_words(0x411,request,false);}
    catch(...) {impl_->failed=true;throw;}
}
void Session::shutdown_outputs() {
    if(!ready() || !impl_->outputs)throw std::logic_error("native CRI outputs are not initialized");
    if(impl_->mono.state!=SourceState::Idle)throw std::logic_error("stop native source and await acknowledgement before shutdown");
    try {
        impl_->rpc_words(0x40d,{},false);impl_->outputs=false;
        if(impl_->monoPool && !impl_->host->freeBuffer(impl_->monoPool))throw std::runtime_error("native source scratch ownership lost");
        impl_->monoPool=0;
    }
    catch(...) {impl_->failed=true;throw;}
}
Session::OutputState Session::advance_outputs() {
    if(!ready() || !impl_->outputs)throw std::logic_error("native CRI outputs are not initialized");
    try {
        impl_->services.setEeCycle(impl_->clock());
        auto *mixer=impl_->host->advanceTo(impl_->services.eeCycles);
        impl_->source_after_advance();
        const auto stats=mixer->stats();
        return {{mixer->inputPlaying(0),mixer->inputPlaying(1)},
                {mixer->inputOffset(0),mixer->inputOffset(1)},stats.frames,stats.halves};
    } catch(...) {impl_->failed=true;throw;}
}
std::size_t Session::take_pcm(std::span<std::int16_t> stereo) {
    if(stereo.size()%2)throw std::invalid_argument("native CRI PCM requires whole stereo frames");
    if(!ready() || !impl_->outputs)throw std::logic_error("native CRI outputs are not initialized");
    try {
        impl_->services.setEeCycle(impl_->clock());
        auto *mixer=impl_->host->advanceTo(impl_->services.eeCycles);
        impl_->source_after_advance();
        return mixer->take(stereo.data(),stereo.size()/2);
    } catch(...) {impl_->failed=true;throw;}
}
Session::SourceState Session::mono_state() const { return impl_->mono.state; }
void Session::begin_mono_pcm(std::span<const std::int16_t> samples,std::uint32_t status_ee) {
    if(!ready() || !impl_->outputs || impl_->mono.state!=SourceState::Idle || !impl_->transports.empty())
        throw std::logic_error("native mono source requires initialized exclusive session");
    // Qualified finite input: one bounded planar signed16 48k block, not ADX data.
    if(samples.empty() || samples.size()>2048 || samples.size()%256 || (status_ee&63u))
        throw std::invalid_argument("native mono source geometry");
    bozo::libs::Guest guest(impl_->ram.data(),static_cast<std::uint32_t>(impl_->ram.size()));
    guest.in(status_ee,2176);
    auto &source=impl_->mono;
    try {
        if(!impl_->monoPool)impl_->monoPool=impl_->host->allocateBuffer(1024);
        source.capacity=static_cast<std::uint32_t>(samples.size()*2);
        source.buffer=impl_->host->allocateBuffer(source.capacity);
        source.transportBuffer=impl_->host->allocateBuffer(2176);
        if(!impl_->monoPool || !source.buffer || !source.transportBuffer ||
           (impl_->monoPool&63u) || (source.buffer&63u) || (source.transportBuffer&31u))
            throw std::runtime_error("native mono source storage unavailable");
        source.statusEe=status_ee&0x1fffffffu;
        impl_->source_rpc(0x40a,{1,impl_->monoPool,1024});
        source.queue=impl_->source_rpc(0x420,{source.buffer,source.capacity,0},1)[0];
        if(source.queue<0x112590u || source.queue>=0x114590u || (source.queue-0x112590u)%64)
            throw std::runtime_error("native mono queue identity mismatch");
        const auto chunk=impl_->source_rpc(0x426,{source.queue,0,source.capacity},2);
        if(chunk[0]<source.buffer || chunk[1]!=source.capacity ||
           std::uint64_t(chunk[0])+chunk[1]>std::uint64_t(source.buffer)+source.capacity)
            throw std::runtime_error("native mono acquire outside owned source");
        auto bytes=impl_->host->allocatedBuffer(chunk[0],chunk[1]);
        for(std::size_t i=0;i<samples.size();++i) {
            const auto value=static_cast<std::uint16_t>(samples[i]);
            bytes[i*2]=std::uint8_t(value);bytes[i*2+1]=std::uint8_t(value>>8);
        }
        impl_->source_rpc(0x428,{source.queue,1,chunk[0],chunk[1]});
        source.stream=impl_->source_rpc(0x408,{1,0,source.queue,0},1)[0];
        if(source.stream<0x10e770u || source.stream>=0x10e770u+16u*28u || (source.stream-0x10e770u)%28)
            throw std::runtime_error("native mono stream identity mismatch");
        source.transportRecord=impl_->source_rpc(2,{1,status_ee,source.transportBuffer,2176},1)[0];
        if(source.transportRecord!=0x10e2d4u)throw std::runtime_error("native command transport refused");
        // Caller explicitly leases this status block; remove stale acknowledgements.
        std::fill(impl_->ram.begin()+source.statusEe,impl_->ram.begin()+source.statusEe+2176,0);
        source.sequence=0;source.stopRequested=false;impl_->publish_source(false);
    } catch(...) {impl_->failed=true;throw;} // reset retains/reclaims every partially admitted allocation
}
void Session::request_stop_mono() {
    if(!ready() || impl_->mono.state==SourceState::Idle)throw std::logic_error("native mono source is not active");
    try {
        impl_->mono.stopRequested=true;
        if(impl_->mono.state==SourceState::Playing)impl_->publish_source(true);
    } catch(...) {impl_->failed=true;throw;}
}
std::uint32_t Session::queued_mono_bytes() {
    if(!ready() || impl_->mono.state==SourceState::Idle)throw std::logic_error("native mono source is not active");
    try {
        const auto bytes=impl_->source_rpc(0x429,{impl_->mono.queue,1},1)[0];
        if(bytes>impl_->mono.capacity)throw std::runtime_error("native mono queue size drift");
        return bytes;
    } catch(...) {impl_->failed=true;throw;}
}
void Session::reset() {
    auto replacement = std::make_unique<Impl>(impl_->ram,impl_->clock);
    impl_ = std::move(replacement);
    ++generation_;
}
}
