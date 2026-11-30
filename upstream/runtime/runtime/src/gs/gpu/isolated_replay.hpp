#pragma once
// GPU-only fixed-command reraster. Every shader binding is owned; a live GS
// buffer can only be a COPY SOURCE during begin(). Not animation interpolation.
#include <at1/hal.h>
#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace ps2::gs::isolated_replay {
struct CacheWrite { std::uint64_t offset{}; std::vector<std::uint32_t> words; };
class Resources {
    static constexpr unsigned kStride=256;
    At1HalDevice device_{};At1HalQueue queue_{};At1HalBindGroupLayout layout_{};
    std::array<At1HalBuffer,8> initial_{},work_{};
    std::array<std::uint64_t,8> sizes_{};
    bool ready_{};
    struct Owned {
        At1HalBuffer params{},data{};At1HalBindGroup group{};
        std::vector<At1HalBuffer> uploads;
        Owned()=default;Owned(const Owned&)=delete;Owned&operator=(const Owned&)=delete;
        ~Owned(){if(group)at1HalBindGroupRelease(group);if(params)at1HalBufferRelease(params);if(data)at1HalBufferRelease(data);for(auto b:uploads)if(b)at1HalBufferRelease(b);}
    };
    At1HalBuffer buffer(std::uint64_t bytes,At1HalBufferUsage usage) const {
        At1HalBufferDescriptor d=AT1_HAL_BUFFER_DESCRIPTOR_INIT;d.size=bytes;d.usage=usage;
        return at1HalDeviceCreateBuffer(device_,&d);
    }
public:
    Resources()=default;Resources(const Resources&)=delete;Resources&operator=(const Resources&)=delete;
    ~Resources(){reset();}
    void reset(){for(auto &b:initial_){if(b)at1HalBufferRelease(b);b=nullptr;}for(auto &b:work_){if(b)at1HalBufferRelease(b);b=nullptr;}ready_=false;}
    bool ready()const{return ready_;}
    At1HalBuffer working(unsigned binding)const{return binding<8?work_[binding]:nullptr;}
    std::uint64_t bytes(unsigned binding)const{return binding<8?sizes_[binding]:0;}
    bool begin(At1HalDevice device,At1HalQueue queue,At1HalBindGroupLayout layout,
               const std::array<At1HalBuffer,8>&sources,std::uint64_t budget=512ull<<20) {
        reset();device_=device;queue_=queue;layout_=layout;
        if(!device||!queue||!layout)return false;
        std::uint64_t total=0;
        for(unsigned i=0;i<8;++i){if(i==2||i==3)continue;
            if(!sources[i]||!(at1HalBufferGetUsage(sources[i])&At1HalBufferUsage_CopySrc))return false;
            sizes_[i]=at1HalBufferGetSize(sources[i]);
            if(!sizes_[i]||sizes_[i]%4||sizes_[i]>budget/2||total>budget-2*sizes_[i])return false;
            total+=2*sizes_[i];
        }
        for(unsigned i=0;i<8;++i){if(i==2||i==3)continue;
            initial_[i]=buffer(sizes_[i],At1HalBufferUsage_CopySrc|At1HalBufferUsage_CopyDst);
            work_[i]=buffer(sizes_[i],At1HalBufferUsage_Storage|At1HalBufferUsage_CopySrc|At1HalBufferUsage_CopyDst);
            if(!initial_[i]||!work_[i]){reset();return false;}
        }
        auto enc=at1HalBeginEncoding(device_,nullptr);if(!enc){reset();return false;}
        for(unsigned i=0;i<8;++i)if(i!=2&&i!=3)
            at1HalEncoderCopyBufferToBuffer(enc,sources[i],0,initial_[i],0,sizes_[i]);
        auto cmd=at1HalEncoderFinish(enc,nullptr);at1HalEncoderRelease(enc);
        if(!cmd){reset();return false;}at1HalSubmit(queue_,1,&cmd);at1HalCommandBufferRelease(cmd);
        ready_=true;return true;
    }
    // Internal owned captures, never deserialized guest input. Pipeline lookup
    // supplies unchanged production pipelines, including their specialization.
    template<class Submissions,class Pipeline>
    bool run(const Submissions&subs,Pipeline pipeline,
             std::span<const std::uint32_t> patch={},std::size_t patch_offset=0,
             std::size_t patch_submission=~std::size_t{}) {
        if(!ready_||subs.empty()||subs.size()>1024)return false;
        const typename Submissions::value_type *patched=nullptr;
        if(!patch.empty()){
            const auto index=patch_submission==~std::size_t{}?subs.size()-1:patch_submission;
            if(index>=subs.size())return false;
            patched=&subs[index];
            if(patch_offset>patched->arena.size()||patch.size()>patched->arena.size()-patch_offset)return false;
        }
        std::uint64_t captured=0;
        for(const auto &sub:subs){
            if(sub.params.size()%(kStride/4))return false;
            const std::uint64_t words=std::uint64_t(sub.params.size())+sub.arena.size();
            if(words>(64u<<20)/4||captured>(64u<<20)-words*4)return false;
            captured+=words*4;
            for(const auto &w:sub.cache_writes){
                if(w.offset%4||w.offset>sizes_[6]||w.words.size()>(sizes_[6]-w.offset)/4)return false;
                if(w.words.size()>(64u<<20)/4||captured>(64u<<20)-w.words.size()*4)return false;
                captured+=w.words.size()*4;
            }
            for(const auto &c:sub.commands)
                if(c.param>=sub.params.size()/(kStride/4)||c.x>65535||c.y>65535||!pipeline(c))return false;
        }
        auto enc=at1HalBeginEncoding(device_,nullptr);if(!enc)return false;
        for(unsigned i=0;i<8;++i)if(i!=2&&i!=3)
            at1HalEncoderCopyBufferToBuffer(enc,initial_[i],0,work_[i],0,sizes_[i]);
        bool valid=true;
        try {
        for(const auto &sub:subs){
            Owned owned;
            owned.uploads.reserve(sub.cache_writes.size());
            owned.params=buffer(sub.params.empty()?kStride:sub.params.size()*4,At1HalBufferUsage_Uniform|At1HalBufferUsage_CopyDst);
            owned.data=buffer(sub.arena.empty()?16:sub.arena.size()*4,At1HalBufferUsage_Storage|At1HalBufferUsage_CopyDst);
            if(!owned.params||!owned.data){valid=false;break;}
            if(!sub.params.empty())at1HalQueueWriteBuffer(queue_,owned.params,0,sub.params.data(),sub.params.size()*4);
            if(!sub.arena.empty())at1HalQueueWriteBuffer(queue_,owned.data,0,sub.arena.data(),sub.arena.size()*4);
            // Only the selected private upload changes. Later occluders
            // keep their order and the captured endpoints remain immutable.
            if(&sub==patched)
                at1HalQueueWriteBuffer(queue_,owned.data,patch_offset*4,patch.data(),patch.size()*4);
            for(const auto &w:sub.cache_writes){if(w.words.empty())continue;
                auto b=buffer(w.words.size()*4,At1HalBufferUsage_CopySrc|At1HalBufferUsage_CopyDst);
                if(!b){valid=false;break;}owned.uploads.push_back(b);
                at1HalQueueWriteBuffer(queue_,b,0,w.words.data(),w.words.size()*4);
                // Encoder order preserves each submit's cache version. Queue
                // writes here would incorrectly publish the LAST version first.
                at1HalEncoderCopyBufferToBuffer(enc,b,0,work_[6],w.offset,w.words.size()*4);
            }
            if(!valid)break;
            At1HalBindGroupEntry entries[8];
            for(unsigned i=0;i<8;++i){entries[i]=AT1_HAL_BIND_GROUP_ENTRY_INIT;entries[i].binding=i;
                entries[i].buffer=i==2?owned.params:i==3?owned.data:work_[i];entries[i].size=i==2?kStride:AT1_HAL_WHOLE_SIZE;}
            At1HalBindGroupDescriptor gd=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;gd.layout=layout_;gd.entryCount=8;gd.entries=entries;
            owned.group=at1HalDeviceCreateBindGroup(device_,&gd);if(!owned.group){valid=false;break;}
            auto pass=at1HalEncoderBeginComputePass(enc,nullptr);if(!pass){valid=false;break;}
            for(const auto &c:sub.commands){at1HalComputePassSetPipeline(pass,pipeline(c));const std::uint32_t offset=c.param*kStride;
                at1HalComputePassSetBindGroup(pass,0,owned.group,1,&offset);at1HalComputePassDispatchWorkgroups(pass,c.x,c.y,1);}
            at1HalComputePassEnd(pass);at1HalComputePassRelease(pass);
        }
        } catch(...) {at1HalEncoderRelease(enc);throw;}
        if(!valid){at1HalEncoderRelease(enc);return false;}
        auto cmd=at1HalEncoderFinish(enc,nullptr);at1HalEncoderRelease(enc);
        if(!cmd)return false;
        at1HalSubmit(queue_,1,&cmd);at1HalCommandBufferRelease(cmd);return true;
    }
};
}
