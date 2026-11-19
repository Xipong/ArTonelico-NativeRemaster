#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <span>

// Render admission for the exact retail HiP resource graph. This does not run
// callbacks, change a guest visibility field, or grant general plugin access.
namespace at1::model_visibility {
namespace detail {
constexpr std::uint32_t ram_size=32u<<20, heap_floor=0xd27c70;
inline std::uint32_t physical(std::uint32_t a) noexcept {
    if(a>=0x80000000u&&a<0xc0000000u)return a&0x1fffffffu;
    if((a>>28)==2||(a>>28)==3)return a&0x0fffffffu;
    return a;
}
struct Region { std::uint32_t base{},size{}; std::uint64_t owner{}; };
inline constexpr std::uint64_t owner(unsigned kind,std::uint32_t address) noexcept {
    return (std::uint64_t(kind)<<32)|address;
}
inline bool overlaps(Region a,Region b) noexcept {
    return std::uint64_t(a.base)<std::uint64_t(b.base)+b.size&&
           std::uint64_t(b.base)<std::uint64_t(a.base)+a.size;
}
class Proof {
public:
    explicit Proof(std::span<const std::uint8_t> ram):ram_(ram) {}
    bool run(std::uint32_t object,std::uint32_t list,std::uint32_t count,std::uint32_t sp,
             std::uint32_t sorted_entries) noexcept {
        if(ram_.size()!=ram_size||!control(object,608,owner(1,object))||!control(list,4*count))return false;
        // The sorted manager still needs its bucket heads, saved registers
        // and linked entries after a native-only draw returns.
        if(sorted_entries&&(!control(sorted_entries,8*count)||!control(sp+16,32896-16)))return false;
        pool_=physical(word(0xa83708));buffers_=word(0xa8370c);
        if(!buffers_||buffers_>256||!heap(pool_,36*buffers_,4)||!control(0xa83708,8))return false;
        // The original uncached Shape begin rejects an already active build.
        // Nested/cached-only build contexts are outside this admission scope.
        if(word(0xa83710))return false;
        for(const auto slot:{0xa83710u,0xa83740u}) {
            const auto p=physical(word(slot));
            if((p&&(!member(p)||!(word(p+16)&1)))||!control(slot,4,owner(5,slot))||!output(slot,4,owner(5,slot)))return false;
        }
        if(!output(0xa836d8,28)||!output(0xa837b0,64)||!output(0xa83748,4))return false;
        const auto context_owner=physical(word(0x8be684));
        if(!control(0x8be684,4)||!control(context_owner,12))return false;
        const auto context=physical(word(context_owner+8));
        if(!control(context,64))return false;
        const auto root=physical(word(object)),micro_node=physical(word(object+4));
        const auto texture_node=physical(word(object+8)),hierarchy_node=physical(word(object+12));
        const auto common=physical(word(object+20));
        if(!heap(common,256,16)||!output(common,256)||!enqueue(root))return false;
        unsigned micro_seen=0,hierarchy_seen=0,queue_qwords=0,uncached_shapes=0;
        for(unsigned i=0;i<node_count_;++i) {
            const auto p=nodes_[i];
            if(!heap(p,32,16))return false;
            const unsigned children=byte(p+16),data=byte(p+17);
            if(children>127||data>127||!heap(p,32+16*(children+data),16)||
               !control(p,32+16*(children+data),owner(2,p)))return false;
            for(unsigned j=0;j<children+data;++j) {
                const auto edge=p+32+16*j,q=physical(word(edge+8));
                if(!heap(q,16,16)||((quad(edge)^quad(q))&0x00ffffff00ffff00ull))return false;
                if(j<children) { if(!enqueue(q))return false; }
                else {
                    const auto indirect=(byte(edge+3)&8)!=0;
                    if(!control(q,indirect?20:16))return false;
                    const auto payload=indirect?physical(word(q+16)):q+16;
                    if(!range(payload,4))return false;
                }
            }
            const auto fn=word(p+8),state=physical(word(p+24));
            switch(fn) {
            case 0: break; // Original Frame/container node.
            case 0x3360d0:
                if(p!=micro_node||++micro_seen!=1||!heap(state,56,16))return false;
                queue_qwords+=2;
                micro_=state;
                if(!control(state,16)||!control(state+36,20)||!output(state+16,20)||
                   !output(p+28,4,owner(2,p))||lookup(p,quad(0xa638b0))!=common)return false;
                break;
            case 0x338d80:
                if(p!=hierarchy_node||++hierarchy_seen!=1||!heap(state,16,16))return false;
                hierarchy_=state;
                if(!control(state,12)||!output(state+12,4))return false;
                break;
            case 0x336d70: case 0x33afe8: {
                const auto size=fn==0x336d70?16u:20u;
                ++queue_qwords;
                if(!heap(state,size,16)||!control(state,4)||!control(state+8,size-8)||
                   !output(state+4,4)||word(state+4)>2)return false;
                if(word(state+4)!=1&&!packet(word(state+8)))return false;
                if(p==texture_node&&!output(p+28,4,owner(2,p)))return false;
                break;
            }
            case 0x338378:
                if(!heap(state,64,16)||!control(state,64))return false;
                ++queue_qwords;
                uncached_shapes+=(word(state+48)&1)==0;
                break;
            case 0x33c190:
                if(!heap(state,16,16)||!control(state,16)||!output(p+28,4,owner(2,p)))return false;
                break;
            default: return false; // Anime, Skin and unregistered/dynamic callbacks.
            }
        }
        if(micro_seen!=1||hierarchy_seen!=1||physical(word(hierarchy_node+28))!=object+40||
           physical(word(object+40))!=object+320)return false;
        if(texture_node) {
            bool found=false;for(unsigned i=0;i<node_count_;++i)found|=nodes_[i]==texture_node;
            if(!found||word(texture_node+8)!=0x336d70||!output(object+32,8,owner(1,object)))return false;
        }
        const auto n=word(micro_+52),packets=physical(word(micro_+36)),flags=physical(word(micro_+40));
        if(!n||n>256||!control(packets,4*n)||!control(flags,4*n)||!packet(word(micro_+44)))return false;
        for(unsigned i=0;i<n;++i)if(!packet(word(packets+4*i)))return false;

        const auto h=physical(word(hierarchy_)),m=physical(word(hierarchy_+4));
        const auto pivot=physical(word(hierarchy_+8));
        if(!heap(h,16,16)||!heap(m,16,16))return false;
        const auto bones=word(h+12);
        if(!bones||bones>512||word(m+12)!=bones||!control(h,16+64*bones)||
           !heap(m,16+144*bones,16)||!control(m,16)||
           (pivot&&!control(pivot,16+16*bones)))return false;
        // Bound the guest stack writes of both recursive walkers, including
        // Hrchy's 416-byte frame and the SDK/helper/caller frames around it.
        const auto stack_bytes=4096+144*node_count_+416*bones;
        if(sp<0x100000+stack_bytes||!control(sp-stack_bytes,stack_bytes+16,owner(4,sp))||
           !output(sp-stack_bytes,stack_bytes+16,owner(4,sp)))return false;
        // Every parent chain must terminate; the source recursive traversal
        // otherwise need not visit a cycle, and its writes cannot be bounded.
        for(unsigned i=0;i<bones;++i) {
            auto parent=word(h+16+64*i+52);unsigned steps=0;
            while(parent!=~0u) {
                if(parent>=bones||++steps>bones)return false;
                parent=word(h+16+64*parent+52);
            }
            const auto record=m+16+144*i;
            if(!control(record,8)||!control(record+12,4)||!output(record+16,128))return false;
        }
        for(unsigned i=0;i<node_count_;++i) {
            const auto p=nodes_[i],fn=word(p+8),state=physical(word(p+24));
            if(fn==0x33c190) {
                if(word(state)!=bones||physical(word(state+8))!=m+16||physical(word(state+12))!=common||
                   !control(physical(word(state+4)),32*bones))return false;
                for(unsigned j=0;j<bones;++j)if(!output(m+16+144*j+8,4))return false;
            }
            if(fn==0x338378) {
                if(physical(word(state+12))!=m)return false;
                if(word(state+48)&1) { if(!packet(word(state+60)))return false; }
                else {
                    const auto mesh=physical(word(state)),indices=physical(word(state+52));
                    if(!range(mesh,16)||!control(mesh,16))return false;
                    const auto meshes=word(mesh+12),ids=physical(word(state+56));
                    if(!meshes||meshes>512||!control(indices,4*bones)||!control(ids,4*meshes))return false;
                    for(unsigned j=0;j<bones;++j) {
                        const auto index=word(indices+4*j);
                        if(index!=~0u&&!packet_id(index))return false;
                        const auto mesh_id=word(m+16+144*j+12);
                        if(mesh_id!=~0u&&mesh_id>=meshes)return false;
                        if(mesh_id!=~0u&&!packet_id(word(ids+4*mesh_id)))return false;
                    }
                }
            }
        }
        // The SDK owns a bounded array of 36-byte packet-buffer descriptors.
        // Cover every buffer it may select while extending the original DMA
        // chain, including a switch to a fresh descriptor. No heap allocator
        // or dynamic callback is invoked by these draw callbacks.
        const auto callback_writes=write_count_;
        std::array<Region,256> buffer_ranges{};
        for(unsigned i=0;i<buffers_;++i) {
            const auto d=pool_+36*i,first=physical(word(d)),last=physical(word(d+4));
            const auto cursor=physical(word(d+8));
            if((last&15)||(cursor&15)||last<=first||!heap(first,last-first,16)||cursor<first||cursor>last||
               word(d+12)!=(last-cursor)/16||
               !control(d,36,owner(3,d))||!output(d+8,28,owner(3,d))||!output(first,last-first))return false;
            buffer_ranges[i]={first,last-first,0};
            for(unsigned j=0;j<i;++j)if(overlaps(buffer_ranges[i],buffer_ranges[j]))return false;
            for(unsigned j=0;j<callback_writes;++j)if(overlaps(buffer_ranges[i],writes_[j]))return false;
            for(unsigned offset:{20u,24u,28u}) {
                const auto link=physical(word(d+offset));if(link&&!member(link))return false;
            }
            for(unsigned offset:{20u,24u}) {
                auto p=physical(word(d+offset));unsigned steps=0;
                while(p) { if(++steps>buffers_||p==d)return false;p=physical(word(p+offset));if(p&&!member(p))return false; }
            }
            const auto next=physical(word(d+24)),previous=physical(word(d+20));
            if(!(word(d+16)&1)&&(next||previous))return false;
            if((next&&physical(word(next+20))!=d)||(previous&&physical(word(previous+24))!=d))return false;
            auto head=d;while(word(head+20))head=physical(word(head+20));
            const auto declared=physical(word(d+28));if(declared&&declared!=head)return false;
        }
        // Keep every additional source draw on the SDK's successful path.
        // Each queue CALL needs one qword plus the writer's spare-qword test;
        // Shape emits two GIF references, a FLUSH, a RET and at most three
        // qwords per bone. No extension allocation is needed with these bounds.
        const auto queue=physical(word(0xa83740)),shape_qwords=uncached_shapes?4+3*bones:0u;
        if(queue&&word(queue+12)<queue_qwords+1)return false;
        const auto required=uncached_shapes+(queue?0u:1u);
        const auto capacity=queue?shape_qwords:((shape_qwords>queue_qwords+1)?shape_qwords:queue_qwords+1);
        unsigned selected=0;
        for(unsigned i=0;i<buffers_&&selected<required;++i) {
            const auto d=pool_+36*i;
            if(!(word(d+16)&1)) { if(word(d+12)<capacity)return false;++selected; }
        }
        if(selected!=required)return false;
        for(unsigned i=0;i<write_count_;++i)for(unsigned j=0;j<control_count_;++j) {
            const auto a=writes_[i],b=controls_[j];
            if(overlaps(a,b)&&(!a.owner||a.owner!=b.owner))return false;
        }
        return true;
    }
private:
    bool range(std::uint32_t p,std::uint32_t n)const noexcept {
        return p>=0x100000&&p<ram_size&&n&&n<=ram_size-p;
    }
    bool heap(std::uint32_t p,std::uint32_t n,unsigned alignment)const noexcept {
        return p>=heap_floor&&!(p&(alignment-1))&&range(p,n);
    }
    std::uint32_t word(std::uint32_t p)const noexcept {
        std::uint32_t v{};if(range(p,4))std::memcpy(&v,ram_.data()+p,4);return v;
    }
    std::uint64_t quad(std::uint32_t p)const noexcept {
        std::uint64_t v{};if(range(p,8))std::memcpy(&v,ram_.data()+p,8);return v;
    }
    unsigned byte(std::uint32_t p)const noexcept { return range(p,1)?ram_[p]:255; }
    bool control(std::uint32_t p,std::uint32_t n,std::uint64_t owner=0)noexcept {
        if(!range(p,n)||control_count_==controls_.size())return false;
        controls_[control_count_++]={p,n,owner};return true;
    }
    bool output(std::uint32_t p,std::uint32_t n,std::uint64_t owner=0)noexcept {
        if(!range(p,n)||write_count_==writes_.size())return false;
        writes_[write_count_++]={p,n,owner};return true;
    }
    bool enqueue(std::uint32_t p)noexcept {
        if(node_count_==nodes_.size())return false;
        for(unsigned i=0;i<node_count_;++i)if(nodes_[i]==p)return false;
        nodes_[node_count_++]=p;return true;
    }
    bool packet(std::uint32_t raw)noexcept {
        const auto p=physical(raw);
        if(!member(p)||!(word(p+16)&1))return false;
        const auto source=chain_head(p),queue=physical(word(0xa83740));
        if(!source||(queue&&(!chain_head(queue)||source==chain_head(queue))))return false;
        return control(p,4);
    }
    std::uint32_t chain_head(std::uint32_t p)const noexcept {
        for(unsigned i=0;i<buffers_;++i) {
            if(!member(p))return 0;
            const auto previous=physical(word(p+20));
            if(!previous)return p;
            p=previous;
        }
        return 0;
    }
    bool member(std::uint32_t p)const noexcept { return p>=pool_&&(p-pool_)%36==0&&(p-pool_)/36<buffers_; }
    bool packet_id(std::uint32_t id)noexcept {
        // 32E518 assigns this temporary ID to a fresh Shape packet before
        // later ID lookups. It cannot name a stable pre-existing source.
        if(id==0x8fffffffu)return false;
        for(unsigned i=0;i<buffers_;++i)if(word(pool_+36*i+32)==id)
            return packet(word(pool_+36*i+28));
        return false;
    }
    std::uint32_t lookup(std::uint32_t node,std::uint64_t id)const noexcept {
        const unsigned children=byte(node+16),count=byte(node+17);
        for(unsigned i=0;i<count;++i) {
            const auto edge=node+32+16*(children+i);
            if((quad(edge)^id)&0x00ffffff00ffff00ull)continue;
            const auto header=physical(word(edge+8));
            return (byte(edge+3)&8)?physical(word(header+16)):header+16;
        }
        return 0;
    }
    std::span<const std::uint8_t> ram_;
    std::array<std::uint32_t,256> nodes_{};
    std::array<Region,4096> controls_{},writes_{};
    unsigned node_count_{},control_count_{},write_count_{};
    std::uint32_t micro_{},hierarchy_{},pool_{},buffers_{};
};
}
inline bool render_graph(std::span<const std::uint8_t> ram,std::uint32_t object,
                         std::uint32_t list,std::uint32_t count,std::uint32_t sp,
                         std::uint32_t sorted_entries=0)noexcept {
    return detail::Proof(ram).run(object,list,count,sp,sorted_entries);
}
}
