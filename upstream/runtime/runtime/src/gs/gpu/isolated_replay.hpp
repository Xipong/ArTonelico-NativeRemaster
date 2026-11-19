#pragma once
// GPU-only fixed-command reraster. Every shader binding is owned; a live GS
// buffer can only be a COPY SOURCE during begin(). Not animation interpolation.
#include <webgpu/webgpu.h>
#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace ps2::gs::isolated_replay {
struct CacheWrite { std::uint64_t offset{}; std::vector<std::uint32_t> words; };
class Resources {
    static constexpr unsigned kStride=256;
    WGPUDevice device_{};WGPUQueue queue_{};WGPUBindGroupLayout layout_{};
    std::array<WGPUBuffer,8> initial_{},work_{};
    std::array<std::uint64_t,8> sizes_{};
    bool ready_{};
    struct Owned {
        WGPUBuffer params{},data{};WGPUBindGroup group{};
        std::vector<WGPUBuffer> uploads;
        Owned()=default;Owned(const Owned&)=delete;Owned&operator=(const Owned&)=delete;
        ~Owned(){if(group)wgpuBindGroupRelease(group);if(params)wgpuBufferRelease(params);if(data)wgpuBufferRelease(data);for(auto b:uploads)if(b)wgpuBufferRelease(b);}
    };
    WGPUBuffer buffer(std::uint64_t bytes,WGPUBufferUsage usage) const {
        WGPUBufferDescriptor d=WGPU_BUFFER_DESCRIPTOR_INIT;d.size=bytes;d.usage=usage;
        return wgpuDeviceCreateBuffer(device_,&d);
    }
public:
    Resources()=default;Resources(const Resources&)=delete;Resources&operator=(const Resources&)=delete;
    ~Resources(){reset();}
    void reset(){for(auto &b:initial_){if(b)wgpuBufferRelease(b);b=nullptr;}for(auto &b:work_){if(b)wgpuBufferRelease(b);b=nullptr;}ready_=false;}
    bool ready()const{return ready_;}
    WGPUBuffer working(unsigned binding)const{return binding<8?work_[binding]:nullptr;}
    std::uint64_t bytes(unsigned binding)const{return binding<8?sizes_[binding]:0;}
    bool begin(WGPUDevice device,WGPUQueue queue,WGPUBindGroupLayout layout,
               const std::array<WGPUBuffer,8>&sources,std::uint64_t budget=512ull<<20) {
        reset();device_=device;queue_=queue;layout_=layout;
        if(!device||!queue||!layout)return false;
        std::uint64_t total=0;
        for(unsigned i=0;i<8;++i){if(i==2||i==3)continue;
            if(!sources[i]||!(wgpuBufferGetUsage(sources[i])&WGPUBufferUsage_CopySrc))return false;
            sizes_[i]=wgpuBufferGetSize(sources[i]);
            if(!sizes_[i]||sizes_[i]%4||sizes_[i]>budget/2||total>budget-2*sizes_[i])return false;
            total+=2*sizes_[i];
        }
        for(unsigned i=0;i<8;++i){if(i==2||i==3)continue;
            initial_[i]=buffer(sizes_[i],WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
            work_[i]=buffer(sizes_[i],WGPUBufferUsage_Storage|WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
            if(!initial_[i]||!work_[i]){reset();return false;}
        }
        auto enc=wgpuDeviceCreateCommandEncoder(device_,nullptr);if(!enc){reset();return false;}
        for(unsigned i=0;i<8;++i)if(i!=2&&i!=3)
            wgpuCommandEncoderCopyBufferToBuffer(enc,sources[i],0,initial_[i],0,sizes_[i]);
        auto cmd=wgpuCommandEncoderFinish(enc,nullptr);wgpuCommandEncoderRelease(enc);
        if(!cmd){reset();return false;}wgpuQueueSubmit(queue_,1,&cmd);wgpuCommandBufferRelease(cmd);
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
        auto enc=wgpuDeviceCreateCommandEncoder(device_,nullptr);if(!enc)return false;
        for(unsigned i=0;i<8;++i)if(i!=2&&i!=3)
            wgpuCommandEncoderCopyBufferToBuffer(enc,initial_[i],0,work_[i],0,sizes_[i]);
        bool valid=true;
        try {
        for(const auto &sub:subs){
            Owned owned;
            owned.uploads.reserve(sub.cache_writes.size());
            owned.params=buffer(sub.params.empty()?kStride:sub.params.size()*4,WGPUBufferUsage_Uniform|WGPUBufferUsage_CopyDst);
            owned.data=buffer(sub.arena.empty()?16:sub.arena.size()*4,WGPUBufferUsage_Storage|WGPUBufferUsage_CopyDst);
            if(!owned.params||!owned.data){valid=false;break;}
            if(!sub.params.empty())wgpuQueueWriteBuffer(queue_,owned.params,0,sub.params.data(),sub.params.size()*4);
            if(!sub.arena.empty())wgpuQueueWriteBuffer(queue_,owned.data,0,sub.arena.data(),sub.arena.size()*4);
            // Only the selected private upload changes. Later occluders
            // keep their order and the captured endpoints remain immutable.
            if(&sub==patched)
                wgpuQueueWriteBuffer(queue_,owned.data,patch_offset*4,patch.data(),patch.size()*4);
            for(const auto &w:sub.cache_writes){if(w.words.empty())continue;
                auto b=buffer(w.words.size()*4,WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
                if(!b){valid=false;break;}owned.uploads.push_back(b);
                wgpuQueueWriteBuffer(queue_,b,0,w.words.data(),w.words.size()*4);
                // Encoder order preserves each submit's cache version. Queue
                // writes here would incorrectly publish the LAST version first.
                wgpuCommandEncoderCopyBufferToBuffer(enc,b,0,work_[6],w.offset,w.words.size()*4);
            }
            if(!valid)break;
            WGPUBindGroupEntry entries[8];
            for(unsigned i=0;i<8;++i){entries[i]=WGPU_BIND_GROUP_ENTRY_INIT;entries[i].binding=i;
                entries[i].buffer=i==2?owned.params:i==3?owned.data:work_[i];entries[i].size=i==2?kStride:WGPU_WHOLE_SIZE;}
            WGPUBindGroupDescriptor gd=WGPU_BIND_GROUP_DESCRIPTOR_INIT;gd.layout=layout_;gd.entryCount=8;gd.entries=entries;
            owned.group=wgpuDeviceCreateBindGroup(device_,&gd);if(!owned.group){valid=false;break;}
            auto pass=wgpuCommandEncoderBeginComputePass(enc,nullptr);if(!pass){valid=false;break;}
            for(const auto &c:sub.commands){wgpuComputePassEncoderSetPipeline(pass,pipeline(c));const std::uint32_t offset=c.param*kStride;
                wgpuComputePassEncoderSetBindGroup(pass,0,owned.group,1,&offset);wgpuComputePassEncoderDispatchWorkgroups(pass,c.x,c.y,1);}
            wgpuComputePassEncoderEnd(pass);wgpuComputePassEncoderRelease(pass);
        }
        } catch(...) {wgpuCommandEncoderRelease(enc);throw;}
        if(!valid){wgpuCommandEncoderRelease(enc);return false;}
        auto cmd=wgpuCommandEncoderFinish(enc,nullptr);wgpuCommandEncoderRelease(enc);
        if(!cmd)return false;
        wgpuQueueSubmit(queue_,1,&cmd);wgpuCommandBufferRelease(cmd);return true;
    }
};
}
