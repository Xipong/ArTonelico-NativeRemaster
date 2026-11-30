using Cell=std::pair<int,int>;
using Sample=std::array<double,4>;
using Pixels=std::map<Cell,Sample>;
void check(bool value){if(!value)throw std::runtime_error("discrete raster oracle mismatch");}
Pixels raster() {
    Pixels out;
    // Triangle-list geometry is the renderer input, not a required number or
    // arrangement of triangles per source cell. Sample the resulting coverage.
    check(LV.vertices.size()%3==0);
    for(std::size_t i=0;i<LV.vertices.size();i+=3) {
        const auto &a=LV.vertices[i],&b=LV.vertices[i+1],&c=LV.vertices[i+2];
        const double area=(b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x);
        if(area==0)continue;
        const int l=int(std::floor(std::min({a.x,b.x,c.x}))),r=int(std::ceil(std::max({a.x,b.x,c.x})));
        const int t=int(std::floor(std::min({a.y,b.y,c.y}))),d=int(std::ceil(std::max({a.y,b.y,c.y})));
        for(int y=t;y<d;++y)for(int x=l;x<r;++x) {
            const double px=x+.5,py=y+.5;
            const double u=((b.x-px)*(c.y-py)-(b.y-py)*(c.x-px))/area;
            const double v=((c.x-px)*(a.y-py)-(c.y-py)*(a.x-px))/area;
            const double w=1-u-v;
            if(u < -1e-7 || v < -1e-7 || w < -1e-7)continue;
            out[{x,y}]={u*a.r+v*b.r+w*c.r,u*a.fog+v*b.fog+w*c.fog,
                        u*a.z+v*b.z+w*c.z,u*a.s+v*b.s+w*c.s};
        }
    }
    return out;
}
void same(const Pixels &actual,const Pixels &expected) {
    check(actual.size()==expected.size());
    for(const auto &[cell,want]:expected) {
        const auto at=actual.find(cell);check(at!=actual.end());
        for(unsigned k=0;k<want.size();++k)check(std::abs(at->second[k]-want[k])<1e-5);
    }
}
int main(){
    LV.setups.resize(kHwSetup);
    std::array<unsigned,40> setup{};
    std::array<unsigned,28> record{};
    record[1]=2;record[12]=0x80406020;record[13]=0x40e080a0;
    record[11]=31|(231<<8);record[24]=10000;record[25]=std::bit_cast<unsigned>(-99.25f);
    record[15]=std::bit_cast<unsigned>(1.f);record[18]=std::bit_cast<unsigned>(7.f);
    record[17]=record[20]=std::bit_cast<unsigned>(1.f);
    unsigned cases=0;
    for(unsigned clip:{0u,4u})for(int x0=-17;x0<48;x0+=11)for(int y0=-9;y0<40;y0+=11)
    for(int dx=-49;dx<=49;dx+=7)for(int dy=-35;dy<=35;dy+=7) {
        LV.setups[10]=clip|(24u<<16);LV.setups[11]=clip|(20u<<16);
        const float ax=float(x0)/16,ay=float(y0)/16,bx=ax+float(dx)/4,by=ay+float(dy)/4;
        record[4]=std::bit_cast<unsigned>(ax);record[5]=std::bit_cast<unsigned>(ay);
        record[6]=std::bit_cast<unsigned>(bx);record[7]=std::bit_cast<unsigned>(by);
        const unsigned steps=unsigned(std::max(std::fabs(bx-ax),std::fabs(by-ay)));record[8]=steps;
        check(scene_discrete_shape_ok(setup.data(),record.data()));
        Pixels expected;
        for(unsigned i=0;i<std::max(steps,1u);++i) {
            const float phase=steps?float(i)/steps:0;
            const int x=int(std::lround(ax+(bx-ax)*phase)),y=int(std::lround(ay+(by-ay)*phase));
            if(x<int(clip)||x>24||y<int(clip)||y>20)continue;
            // First source sample owns a repeated cell, independent of the
            // renderer's emitted mesh and batching choices.
            expected.try_emplace(Cell{x,y},Sample{double(int(32.f+128.f*phase)),double(int(31.f+200.f*phase)),
                double(float((10000+std::floor(-99.25f*phase))/16777216.0)),double(1.f*(1-phase)+7.f*phase)});
        }
        LV.vertices.clear();scene_discrete_shape_vertices(record.data(),0);
        same(raster(),expected);++cases;
    }
    // Malformed geometry is refused before emitting a drawable result.
    record[4]=std::bit_cast<unsigned>(std::numeric_limits<float>::infinity());
    check(!scene_discrete_shape_ok(setup.data(),record.data()));
    record[4]=0;record[6]=std::bit_cast<unsigned>(1.f);record[8]=9000;
    check(!scene_discrete_shape_ok(setup.data(),record.data()));
    record[8]=1;record[25]=std::bit_cast<unsigned>(std::numeric_limits<float>::quiet_NaN());
    check(!scene_discrete_shape_ok(setup.data(),record.data()));

    // Source clipping and physical coverage remain correct at fractional scale.
    record[1]=3;record[5]=0;
    LV.setups[10]=639u<<16;LV.setups[11]=447u<<16;
    for(unsigned width:{640u,1365u,2557u})for(int cell:{-2,-1,0,1,638,639,640,641,2048}) {
        record[4]=unsigned(cell);LV.vertices.clear();scene_discrete_shape_vertices(record.data(),0);
        scene_discrete_target_edges(0,width,448,640,448);
        unsigned visible=0;
        for(unsigned px=0;px<width;++px) {
            const double logical=(double(px)+.5)*640/width;
            visible+=logical>=cell&&logical<cell+1;
        }
        if(cell<0||cell>=640){check(LV.vertices.empty()&&visible==0);continue;}
        check(!LV.vertices.empty());
        const auto [lo,hi]=std::minmax_element(LV.vertices.begin(),LV.vertices.end(),[](const auto &a,const auto &b){return a.x<b.x;});
        check(std::abs((hi->x-lo->x)*width/640-visible)<.001f);
    }
    std::cout<<cases<<" discrete coverage and attributes PASS\n";
}
