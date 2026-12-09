#pragma once

// These original-source witnesses stop at the existing template/renderer
// boundary. One controlled completed draw marker represents that endpoint;
// source actions and hit rectangles always come from Coordinator's actual
// submitted snapshot. HUD packet authentication and native color retention
// are exercised separately by the portable transport and Vulkan fixtures.
namespace shop_wide {
namespace pg=at1::presented_geometry;
float scale{1.f};
unsigned fault{};
desktop_input::GeometryReceipt shown;
void classic() {
 scale=1.f;fault=0;shown.reset();
 desktop_input::pointer_bridge().reset_scene_timeline(0);
}
void select(float x_scale) {
 scale=x_scale;fault=0;shown.reset();
 auto &transport=desktop_input::pointer_bridge();
 transport.reset_scene_timeline(0);
 transport.publish_environment({true,true,true,1});
 ps2::at1_desktop_pointer::session().frame_boundary(ram());
}
void marker() {
 check(pg::active && pg::issue()==0,"controlled source draw marker");
}
bool acknowledge(std::uint64_t frame,bool success,bool matches) {
 auto &co=ps2::at1_desktop_pointer::session();
 const auto source=at1::hud_source::seal_roster(frame).pointer;
 check(source && source->actions && source->count && source->parts==1 &&
       source->ticket.identity.source==frame && source->ticket.identity.owner==std::uint32_t(dp::Owner::shop),
       "Shop must use the real submitted source/actions");
 pg::Roster roster;
 const auto &t=source->ticket;
 if(fault!=1)roster.accept(t.identity.source,t.identity.serial+(fault==3),t.packet_epoch,0);
 if(fault==2)roster.accept(t.identity.source,t.identity.serial,t.packet_epoch,0);
 auto geometry=roster.complete(*source)?pg::project(source,1000+frame,scale):desktop_input::GeometryReceipt{};
 if(fault==4 && geometry) {
  auto mismatch=std::make_shared<desktop_input::PresentedGeometry>(*geometry);
  ++mismatch->identity.viewport;geometry=std::move(mismatch);
 }
 if(fault==5)geometry.reset(); // successful color ACK alone carries no pointer geometry
 if(!fault)check(geometry && geometry->actions==source->actions,"source action owner lost during projection");
 if(success) {
  desktop_input::pointer_bridge().shown_scene(0,frame,{},geometry);
  shown=geometry;
 }
 return co.on_frame_presented(frame,success,matches,0,geometry);
}
void click(int x,int y) {
 // Independent affine oracle: source centre is fixed; horizontal extent is
 // 4:3 / output aspect. Hit testing must use this displayed coordinate.
 const int nx=int(std::ceil((1.-scale)*32768.+x*65536.*scale/640.));
 const int ny=(y*65536+447)/448;
 desktop_input::pointer_bridge().click(ps2::tick,nx,ny,false);
}
}
