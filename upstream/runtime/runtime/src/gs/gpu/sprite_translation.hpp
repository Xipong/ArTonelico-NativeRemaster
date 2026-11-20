#pragma once
// Geometry operation on an owned replay submission, never a live GS batch.
// This is NOT an identity matcher: callers must establish scene continuity
// before using the resulting frame for presentation. No guest code is invoked.
#include "at1_scene_provenance.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>

namespace ps2::gs::isolated_replay {
struct SpritePatch {
    std::size_t offset{};
    std::array<std::uint32_t,28> words{};
};
template<class Submission>
bool make_sprite_patch(const Submission &owned,const at1_scene_provenance::GpuReceipt &source,
                       float dx,float dy,unsigned scale,unsigned tile,unsigned raster_pipeline,
                       SpritePatch &patch) {
    const auto &p=source.source;
    if(!source.queue_completed||!source.submission||source.submission!=owned.scene_submission||
       !p.serial||p.serial<at1_scene_provenance::minimum_serial.load()||!p.bound||p.rejected||
       !std::isfinite(dx)||!std::isfinite(dy)||scale<1||scale>6||
       (tile!=4&&tile!=8&&tile!=16)||p.command>=owned.commands.size())return false;
    const auto &command=owned.commands[p.command];
    const std::uint64_t param=std::uint64_t(p.param)*64;
    if(command.pipeline!=raster_pipeline||command.param!=p.param||command.x!=source.groups_x||command.y!=source.groups_y||
       param>owned.params.size()||owned.params.size()-param<64||
       !std::equal(source.params.begin(),source.params.end(),owned.params.begin()+param)||
       p.shape<p.batch||(p.shape-p.batch)%28||(p.shape-p.batch)/28>=p.count)return false;
    const std::uint64_t at=std::uint64_t(source.params[1])+p.shape-p.batch;
    const std::uint64_t setup=std::uint64_t(source.params[2])+std::uint64_t(source.shape[0])*40;
    if(at>owned.arena.size()||owned.arena.size()-at<28||setup>owned.arena.size()||owned.arena.size()-setup<40||
       !std::equal(source.shape.begin(),source.shape.end(),owned.arena.begin()+at)||
       !std::equal(source.setup.begin(),source.setup.end(),owned.arena.begin()+setup)||source.shape[1]!=1)return false;
    auto result=source.shape;
    const float x=std::bit_cast<float>(result[4]),y=std::bit_cast<float>(result[5]);
    const float w=std::bit_cast<float>(result[6]),h=std::bit_cast<float>(result[7]);
    if(!std::isfinite(x)||!std::isfinite(y)||!std::isfinite(w)||!std::isfinite(h)||!w||!h)return false;
    const float nx=x+dx,ny=y+dy;
    const auto bounds=[](float a,float size,unsigned scissor,int &lo,int &hi){
        const double l=std::ceil(double(std::min(a,a+size))),r=std::ceil(double(std::max(a,a+size)))-1;
        if(!std::isfinite(l)||!std::isfinite(r)||l<-65536||r>65535)return false;
        lo=std::max(int(scissor&65535),int(l));hi=std::min(int(scissor>>16),int(r));return lo<=hi;
    };
    int x0,x1,y0,y1,ox0,ox1,oy0,oy1;
    if(!bounds(nx,w,source.setup[10],x0,x1)||!bounds(ny,h,source.setup[11],y0,y1)||
       !bounds(x,w,source.setup[10],ox0,ox1)||!bounds(y,h,source.setup[11],oy0,oy1))return false;
    const auto pack=[](int x,int y){return unsigned(x)|(unsigned(y)<<16);};
    if(result[2]!=pack(ox0,oy0)||result[3]!=pack(ox1,oy1))return false;
    // Keep the existing conservative tile lists exactly valid at every sample.
    // Crossing a tile boundary requires a separate re-bin path, not stale lists.
    const auto same=[&](int a,int b,int c,int d){return unsigned(a)*scale/tile==unsigned(c)*scale/tile&&
        ((unsigned(b)+1)*scale-1)/tile==((unsigned(d)+1)*scale-1)/tile;};
    if(!same(x0,x1,ox0,ox1)||!same(y0,y1,oy0,oy1))return false;
    result[2]=pack(x0,y0);result[3]=pack(x1,y1);
    result[4]=std::bit_cast<std::uint32_t>(nx);result[5]=std::bit_cast<std::uint32_t>(ny);
    // No mutation before all checks pass. Attributes/depth/setup/resources,
    // command ordering and all other shapes remain byte-for-byte unchanged.
    patch={static_cast<std::size_t>(at),result};return true;
}
template<class Submission>
bool translate_sprite(Submission &owned,const at1_scene_provenance::GpuReceipt &source,
                      float dx,float dy,unsigned scale,unsigned tile,unsigned raster_pipeline) {
    SpritePatch patch;
    if(!make_sprite_patch(owned,source,dx,dy,scale,tile,raster_pipeline,patch))return false;
    std::copy(patch.words.begin(),patch.words.end(),owned.arena.begin()+patch.offset);return true;
}
}
