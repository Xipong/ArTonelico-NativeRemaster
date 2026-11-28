#include "at1/native_model_cut.hpp"

#include <cassert>
#include <iostream>
#include <iterator>

namespace model=at1::native_model;
namespace cut=model::cut;
namespace author=at1::effect_author;

int main() {
    const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(std::cin),{}};
    const auto retail=model::decode_textured_shape(bytes);
    assert(retail);
    const model::LocalToClip camera{{{1.f/128,0,0,0},{0,1.f/128,0,0},{1.f/2048,0,0,0.5f},{1.f/1024,0,0,1}}};
    author::Material material; material.depth_write=true;
    const auto drawn=model::build_textured_shape_draw(*retail,camera,0,1,17,material,false);
    assert(drawn);
    const cut::Invocation id{{18,2},17,21,24,42};
    const cut::Attachment attachment{51,61,7,640,448,800,560};
    const std::array native_readers{cut::Read{cut::Reader::depth,43,attachment},
                                    cut::Read{cut::Reader::color,52,attachment},
                                    cut::Read{cut::Reader::seal,61,attachment}};
    const cut::Destination owned{id.stamp,attachment,native_readers,cut::Depth::small_f32,true,true,true,true};
    const cut::Source original{id,{{{{0,0,640,448}}},{drawn->image},{drawn->draw}},
                               cut::Depth::small_f32,true,true,true,true,true};
    // Even granting every destination/coverage witness, this actual retail
    // asset cannot participate in this opaque class. The proof checks pixels,
    // not only the owner's material claims or the fact the shape rendered.
    assert(cut::verify(original,owned)==cut::Refusal::material);
    auto source=original;
    auto opaque=std::make_shared<author::RgbaImage>(*retail->pixels);
    for (auto &pixel:opaque->pixels) pixel[3]=255;
    source.group.images[0].pixels=author::Image::Rgba(opaque);
    assert(cut::verify(source,owned)==cut::Refusal::none);

    int prepared=0,commit_calls=0,old_calls=0,new_calls=0;
    const auto prepare=[&](auto expected,auto target,const author::Group &group) -> std::optional<cut::Reservation> {
        ++prepared;
        assert(expected==id && target==attachment && group.passes.size()==1);
        assert(std::get<author::MeshDraw>(group.passes[0]).geometry==drawn->draw.geometry);
        return cut::Reservation{id,attachment,cut::Reservation::State::prepared};
    };
    const auto commit=[&](const cut::Reservation &) { ++commit_calls; ++new_calls; return true; };
    const auto producer=[&](const cut::Source &s,const cut::Destination &dest,auto stage,auto finish) {
        const auto result=cut::deliver(s,dest,stage,finish);
        if (result!=cut::Refusal::none) ++old_calls;
        return result;
    };
    assert(producer(original,owned,prepare,commit)==cut::Refusal::material);
    assert(old_calls==1 && prepared==0 && new_calls==0);
    assert(producer(source,owned,prepare,commit)==cut::Refusal::none);
    assert(old_calls==1 && prepared==1 && new_calls==1 && commit_calls==1);
    auto dest=owned;
    dest.closed=false;
    assert(producer(source,dest,prepare,commit)==cut::Refusal::destination);
    dest=owned; dest.depth=cut::Depth::large_f32;
    assert(producer(source,dest,prepare,commit)==cut::Refusal::destination);
    dest=owned; auto later=native_readers; later[0].reader=cut::Reader::guest_texture; dest.readers=later;
    assert(producer(source,dest,prepare,commit)==cut::Refusal::reader);
    later=native_readers; later[0].reader=cut::Reader::guest_read;
    assert(producer(source,dest,prepare,commit)==cut::Refusal::reader);
    later=native_readers; later[0].source.generation++;
    assert(producer(source,dest,prepare,commit)==cut::Refusal::reader);
    dest=owned; dest.readers={};
    assert(producer(source,dest,prepare,commit)==cut::Refusal::reader);
    auto bad_source=source; bad_source.raster_only_call=false;
    assert(producer(bad_source,owned,prepare,commit)==cut::Refusal::source);
    bad_source=source; std::get<author::MeshDraw>(bad_source.group.passes[0]).count-=3;
    assert(producer(bad_source,owned,prepare,commit)==cut::Refusal::draws);
    bad_source=source; std::get<author::MeshDraw>(bad_source.group.passes[0]).material.depth_write=false;
    assert(producer(bad_source,owned,prepare,commit)==cut::Refusal::material);
    assert(prepared==1 && commit_calls==1 && old_calls==10);

    for (const auto stale:{0,1,2,3,4}) {
        const auto bad_receipt=[&](auto ...input) {
            auto receipt=prepare(input...);
            if (stale==0) receipt->state=cut::Reservation::State::queued;
            if (stale==1) receipt->state=cut::Reservation::State::shadow;
            if (stale==2) receipt->id.geometry_revision++;
            if (stale==3) receipt->target.generation++;
            if (stale==4) receipt->id.order++;
            return receipt;
        };
        assert(producer(source,owned,bad_receipt,commit)==cut::Refusal::delivery);
    }
    assert(prepared==6 && commit_calls==1 && old_calls==15 && new_calls==1);
    const auto fail_commit=[&](const cut::Reservation &) { ++commit_calls; return false; };
    assert(producer(source,owned,prepare,fail_commit)==cut::Refusal::delivery);
    assert(prepared==7 && commit_calls==2 && old_calls==16 && new_calls==1);
    std::cout<<"HiP model cut: retail transparency refusal; one exact synthetic opaque commit; 16 legacy fallbacks\n";
}
