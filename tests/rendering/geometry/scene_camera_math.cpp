#include "at1_scene_camera.hpp"
#include <cassert>
#include <cstring>
#include <limits>
#include <numbers>

using namespace ps2::scene_source;
namespace camera=ps2::scene_camera;
namespace {
bool near(float a,float b,float tolerance=0.00003f) { return std::abs(a-b)<=tolerance; }
Basis rotation(unsigned axis,double degrees) {
    const double radians=degrees*std::numbers::pi/180;
    const float s=float(std::sin(radians)),c=float(std::cos(radians));
    Basis m{{{1,0,0,0},{0,1,0,0},{0,0,1,0}}};
    const unsigned j=(axis+1)%3,k=(axis+2)%3;
    m[j][j]=m[k][k]=c;
    m[j][k]=s;m[k][j]=-s;
    return m;
}
Camera make(unsigned axis=1,double degrees=0,std::uint64_t sample=1) {
    Camera c{};
    c.identity=(std::uint64_t(0x18000)<<32)|0x28000;
    c.generation=(std::uint64_t(1)<<32)|7;
    c.sample=sample;c.axes=rotation(axis,degrees);c.eye={0,0,0,1};c.bias_zoom={0,0,1,0};
    c.view=camera::view_from_pose(c.axes,c.eye,c.bias_zoom);
    c.projection={{{640,0,0,0},{0,640,0,0},{2048,2048,128,1},{0,0,1,0}}};
    return c;
}
Vector transform(const Matrix &m,const Vector &p) {
    Vector result{};
    for(unsigned row=0;row<4;++row)
        for(unsigned col=0;col<4;++col) result[row]+=m[col][row]*p[col];
    return result;
}
void compare(const Matrix &a,const Matrix &b,float tolerance=0.00003f) {
    for(unsigned col=0;col<4;++col)for(unsigned row=0;row<4;++row)
        assert(near(a[col][row],b[col][row],tolerance));
}
}
int main() {
    // Rotation invariants cover every trace/maximum-diagonal quaternion branch
    // and both directions across the +/-180 cut. The expected midpoint comes
    // from an independent angle, not the implementation's quaternion helpers.
    for(unsigned axis=0;axis<3;++axis)for(int degree=-180;degree<180;++degree) {
        auto a=make(axis,degree,10),b=make(axis,degree+24,11);
        const auto held=camera::evaluate(a,a,.5f);
        assert(held && std::memcmp(&held->view,&a.view,sizeof(Matrix))==0 &&
            std::memcmp(&held->projection,&a.projection,sizeof(Matrix))==0);
        for(float alpha:{0.f,.25f,.5f,.75f,1.f}) {
            const auto e=camera::evaluate(a,b,alpha);assert(e);
            assert(e->identity==a.identity && e->generation==a.generation && e->alpha==alpha);
            if(alpha==0 || alpha==1) {
                const auto &source=alpha==0?a:b;
                assert(std::memcmp(&e->view,&source.view,sizeof(Matrix))==0);
                assert(std::memcmp(&e->projection,&source.projection,sizeof(Matrix))==0);
            }
            Basis axes{};
            for(unsigned col=0;col<3;++col)for(unsigned row=0;row<3;++row)axes[col][row]=e->view[row][col];
            assert(camera::detail::rigid(axes));
            if(alpha==.5f)compare(e->view,make(axis,degree+12).view);
        }
    }
    for(unsigned axis=0;axis<3;++axis) {
        auto a=make(axis,179,1),b=make(axis,-179,2);
        compare(camera::evaluate(a,b,.5f)->view,make(axis,180).view);
        auto back=camera::evaluate(b,Camera{a.identity,a.generation,3,a.view,a.projection,a.axes,a.eye,a.bias_zoom},.5f);
        assert(back);compare(back->view,make(axis,180).view);
    }
    auto a=make(),b=make(1,0,2);
    assert(camera::evaluate(a,a,.5f)); // an object may move under a held camera
    a.eye={8,-4,20,1};b.eye={12,8,40,1};
    a.bias_zoom={2,-8,1,0};b.bias_zoom={6,4,2,0};
    a.view=camera::view_from_pose(a.axes,a.eye,a.bias_zoom);
    b.view=camera::view_from_pose(b.axes,b.eye,b.bias_zoom);
    for(unsigned i=0;i<3;++i)b.projection[i][i]*=2;
    for(float alpha:{0.f,.25f,.5f,.75f,1.f}) {
        const auto e=camera::evaluate(a,b,alpha);assert(e);
        const Vector eye={8+4*alpha,-4+12*alpha,20+20*alpha,1};
        const auto p=transform(e->view,eye);
        assert(near(p[0],2+4*alpha) && near(p[1],-8+12*alpha) && near(p[2],0) && p[3]==1);
        assert(near(e->projection[0][0],640*(1+alpha)));
        // The exact matrices used for rendering give picking the same chart.
        const Vector world={30,10,120,1};
        const auto direct=transform(e->projection,transform(e->view,world));
        const auto combined=transform(e->world_to_screen,world);
        for(unsigned i=0;i<4;++i)assert(near(direct[i],combined[i],.05f));
    }
    const auto reject=[&](auto change){auto bad=b;change(bad);assert(!camera::evaluate(a,bad,.5f));};
    reject([](Camera &c){++c.identity;});
    reject([](Camera &c){++c.generation;});
    reject([](Camera &c){c.sample=1;});
    reject([](Camera &c){c.axes[0][0]=-1;}); // reflection is not a rotation
    reject([](Camera &c){c.axes[2][2]=2;});
    reject([](Camera &c){c.eye[3]=0;});
    reject([](Camera &c){c.bias_zoom[2]=0;});
    reject([](Camera &c){c.projection[2][3]=0;});
    reject([](Camera &c){c.projection[3][2]=2;});
    reject([](Camera &c){c.eye[0]=std::numeric_limits<float>::infinity();});
    reject([](Camera &c){c.view[0][0]=std::numeric_limits<float>::quiet_NaN();});
    for(float alpha:{-.01f,1.01f,std::numeric_limits<float>::infinity(),std::numeric_limits<float>::quiet_NaN()})
        assert(!camera::evaluate(a,b,alpha));

    camera::SampleCache cameras;
    const auto &mixed=cameras.get(a,b,.5f);
    const auto expected=camera::evaluate(a,b,.5f);
    assert(mixed && expected && mixed->view==expected->view && mixed->projection==expected->projection &&
        mixed->world_to_screen==expected->world_to_screen);
    const auto copies=std::array{a,b};
    for(unsigned i=0;i<504;++i) {
        const auto next=cameras.get(copies[0],copies[1],.5f);
        assert(next && next->view==expected->view && next->projection==expected->projection);
    }

    auto changed=b;
    changed.projection[2][3]=0;
    assert(!cameras.get(a,changed,.5f)); // same publication numbers, different chart
    assert(cameras.get(a,b,.5f)->world_to_screen==expected->world_to_screen);
    changed=b;
    changed.eye[0]+=32.f; // same identity and projection, a different valid view
    changed.view=camera::view_from_pose(changed.axes,changed.eye,changed.bias_zoom);
    const auto &translated=cameras.get(a,changed,.5f);
    assert(translated && translated->view!=mixed->view);
    const auto &quarter=cameras.get(a,b,.25f);
    assert(quarter && quarter->view!=mixed->view);
    auto signed_zero=a;
    signed_zero.view[0][1]=-0.f;
    assert(signed_zero==a);
    assert(!std::signbit(cameras.get(a,a,.5f)->view[0][1]));
    assert(std::signbit(cameras.get(signed_zero,signed_zero,.5f)->view[0][1]));

    Qmap q{};
    q.version=qmap_version; q.kind=qmap_quad;
    q.anchor={0,0,40,1};
    q.billboard=rotation(1,0);
    q.local={Vector{-2,-2,0,1},Vector{2,-2,0,1},Vector{-2,2,0,1},Vector{2,2,0,1}};
    q.camera=make();
    auto next=q;next.camera=make(1,8,2);
    const auto envelope=camera::qmap_envelope(q,next);
    assert(envelope && envelope->flat_depth);
    auto deformed=next;deformed.local[2][2]=1;
    assert(!camera::qmap_envelope(q,deformed));
    auto cut=next;++cut.camera.generation;
    assert(!camera::qmap_envelope(q,cut));

    // World instances retain their local mesh while both camera and object
    // move. A 180-degree turn must retain scale at the interior sample.
    next=q;
    next.anchor={12,8,60,1};
    next.billboard=rotation(2,180);
    for (unsigned column=0;column<3;++column) {
        for (unsigned row=0;row<3;++row) {
            q.billboard[column][row]*=float(column+1);
            next.billboard[column][row]*=float(2*(column+1));
        }
    }
    const auto source_a=camera::evaluate_instance(q,next,0);
    const auto source_b=camera::evaluate_instance(q,next,1);
    assert(source_a && *source_a==q && source_b && *source_b==next);
    const auto instance=camera::evaluate_instance(q,next,.5);
    assert(instance && instance->local==q.local && (instance->anchor==Vector{6,4,50,1}));
    auto signed_left=q, signed_right=next;
    signed_left.anchor[0]=signed_right.anchor[0]=-0.f;
    const auto signed_anchor=camera::evaluate_instance(signed_left,signed_right,.5);
    assert(signed_anchor && std::signbit(signed_anchor->anchor[0]) &&
           signed_anchor->anchor[1]==4.f && signed_anchor->anchor[2]==50.f);
    const auto batch_first=camera::evaluate_instance(q,next,.5,&cameras);
    auto neighbour=next;
    neighbour.anchor[0]+=16.f;
    const auto batch_second=camera::evaluate_instance(q,neighbour,.5,&cameras);
    assert(batch_first==instance && batch_second && batch_second->camera==batch_first->camera &&
           batch_second->anchor[0]==batch_first->anchor[0]+8.f);
    auto expected_rotation=rotation(2,90);
    for (unsigned column=0;column<3;++column) for (unsigned row=0;row<3;++row)
        assert(near(instance->billboard[column][row],expected_rotation[column][row]*1.5f*float(column+1)));
    for (auto *p:{&q,&next}) for (auto &v:p->billboard[0]) v=-v;
    const auto reflected=camera::evaluate_instance(q,next,.5);
    assert(reflected && near(reflected->billboard[0][1],-1.5f));
    auto reflection_cut=next;
    for (auto &v:reflection_cut.billboard[0]) v=-v;
    assert(!camera::evaluate_instance(q,reflection_cut,.5));
    auto mesh_cut=next;mesh_cut.local[0][0]+=1;
    assert(!camera::evaluate_instance(q,mesh_cut,.5));
    auto camera_cut=next;++camera_cut.camera.generation;
    assert(!camera::evaluate_instance(q,camera_cut,.5));
    auto shear_cut=next;shear_cut.billboard[1][0]+=1;
    assert(!camera::evaluate_instance(q,shear_cut,.5));
    const Matrix transform_a{q.billboard[0],q.billboard[1],q.billboard[2],q.anchor};
    const Matrix transform_b{next.billboard[0],next.billboard[1],next.billboard[2],next.anchor};
    const auto transform_mid=camera::evaluate_transform(transform_a,transform_b,.5);
    assert(transform_mid && (*transform_mid)[3]==reflected->anchor);
    for (unsigned column=0;column<3;++column) assert((*transform_mid)[column]==reflected->billboard[column]);
    assert(camera::evaluate_transform(transform_a,transform_b,0)==transform_a);
    assert(camera::evaluate_transform(transform_a,transform_b,1)==transform_b);

    // Both endpoints have positive representable W, but with rotating view
    // and moving eye the midpoint is behind the original projector plane.
    q.camera=make(1,60,1);next.camera=make(1,-60,2);
    q.camera.eye={-100,0,50,1};next.camera.eye={100,0,50,1};
    for (auto *c:{&q.camera,&next.camera}) {
        c->view=camera::view_from_pose(c->axes,c->eye,c->bias_zoom);
        assert(transform(c->view,q.anchor)[2]>1);
    }
    const auto halfway=camera::evaluate(q.camera,next.camera,.5f);
    assert(halfway && transform(halfway->view,q.anchor)[2]<0);
    assert(!camera::qmap_envelope(q,next));
}
