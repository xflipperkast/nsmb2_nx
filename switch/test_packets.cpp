// Exercise a mixed draw list through the generated Switch packet builder.
#include "raster.cpp"
#include <cassert>
#include "mono.h"
namespace pica {
std::atomic<unsigned> model_vertices{};
bool draw_fills_screen=false;
int draw_anchor=0;
float camera_zoom(){return 1.f;}
DrawGeom draw_geom{};
namespace gpu {
bool active(){ return false; }
void triangle(const Vertex&,const Vertex&,const Vertex&){ abort(); }
}
unsigned pack_lights(const LightingState&,std::vector<uint32_t>&){abort();}
void fragment_lighting(const LightingState&,const float*,const float*,const Rgba*,Rgba&,Rgba&){ abort(); }
}
void sync_source(const void*,size_t){}
void count_projected(unsigned){}
void count_lighting(unsigned,unsigned){}
void count_indexed(unsigned){}
void pack_parallel(size_t n,const std::function<void(size_t,size_t)> &fn){fn(0,n);}
static unsigned submitted=0;
bool dispatch_tiles(std::vector<uint32_t> &w,const std::vector<uint32_t>&r,
                    uint8_t*,size_t,uint8_t*,size_t,unsigned n) {
    if(submitted) {
        assert(n==1 && r.size()==4 && r[3]==0xe0000003u);
        unsigned g=r[2];
        assert(w[g]==r[0] && w[g+1]==r[1] && w[g+3]==g);
        assert(w[7]==g+4+3*24);
        for(unsigned k=0;k<3;k++) {
            assert(w[w[7]+k]==k);
            assert(std::bit_cast<float>(w[g+4+24*k+22])==float(k));
        }
        ++submitted;
        return true;
    }
    assert(n==6 && r.size()==16);
    unsigned cursor=w[7];
    for(unsigned i=0;i<16;i+=4) {
        unsigned base=r[i+2];
        if(i%8==0) {
            assert(r[i+3]==base+48);
            for(unsigned k=0;k<3;k++) assert(w[cursor++]==4*base+k);
        } else {
            assert(r[i+3]==(0xa0000000u|6));
            assert(w[base]==r[i] && w[base+1]==r[i+1]);
            assert(w[base+3]==0x8285);
            for(unsigned k:{0,1,2,2,1,3}) {
                assert(w[cursor++]==k);
                unsigned stream=base+388;
                assert(w[stream]==base && w[stream+2]==(16|(3<<8)|(3<<10)));
                assert(std::bit_cast<float>(w[stream+w[stream+1]/4+4*k])==float(k));
            }
        }
    }
    assert(cursor==w.size());
    submitted++;
    return true;
}
static void check_streams() {
    using namespace pica;
    // Unaligned byte normals, short positions, interleaved skinning
    // attributes and an instance-constant color in the same model.
    std::vector<uint8_t> data(32*23);
    Vec4 tint={{2,3,4,5}};
    for(unsigned i=0;i<23;i++) {
        auto p=data.data()+32*i;
        int16_t position[]={int16_t(-1000-i),int16_t(i),12};
        memcpy(p,position,6);
        p[7]=255; p[8]=i; p[9]=42;
        p[10]=1; p[11]=2; p[12]=255;
        p[13]=42; p[14]=99; p[15]=0;
        p[16]=10; p[17]=i;
    }
    auto p=data.data();
    ModelField fields[]={{p,32,2,3},{p+7,32,0,3},
        {reinterpret_cast<const uint8_t*>(&tint),0,3,4},
        {p+16,32,1,2},{p+16,32,1,2},{p+10,32,1,3},{p+13,32,1,3}};
    std::vector<unsigned> used{2,22,6};
    for(bool compact:{false,true}) {
        IndexedModel m{};
        m.mode=0xa683;
        for(auto &v:m.constants) v={{1,2,3,4}};
        assert(m.capture(fields,2,compact?3:21,compact?used.data():nullptr));
        assert(m.preparePalette(used,2,compact));
        assert(m.constants[28][0]==1 && m.constants[31][0]==1 && m.constants[34][0]==0);
        assert(m.constants[80][1]==2 && m.constants[81][0]==1);
        for(unsigned j=0;j<3;j++) {
            unsigned k=compact ? j : used[j]-2;
            assert(m.read(0,k)[0]==-1000.f-used[j] && m.read(0,k)[3]==1);
            assert(m.read(1,k)[0]==-1 && m.read(1,k)[1]==used[j]);
            assert(m.read(2,k)[3]==5 && m.read(4,k)[1]==used[j]);
            assert(m.read(5,k)[2]==255 && m.read(6,k)[2]==0);
        }
    }
    IndexedModel invalid{};
    invalid.mode=0xa683;
    data[6*32+15]=1;
    assert(invalid.capture(fields,2,3,used.data()));
    assert(!invalid.preparePalette(used,2,true));
}
static void check_mono() {
    MonoDisplay d;
    uint32_t first[]={1,0x168e4560,0x190,0};
    uint32_t second[]={1,0x168e7330,0x190,0};
    uint32_t left[]={3,0x1f0b8000,0x1f000000,0x1a00100,0x1a00100,0x2200};
    uint32_t right[]={3,0x1f0b8000,0x1f0ec000,0x1a00100,0x1a00100,0x2200};
    uint32_t clear[]={2,0x1f0b8000,0,0x1f0ec000,0x1f35c000,0xffff,0x1f390000,0x10001};
    uint32_t bottom[]={1,0x168ea100,0x12460,0};
    for(bool cleared:{false,true}) {
        if(cleared) second[1]=first[1]+0x230;
        for(bool known:{false,true}) {
            assert(!d.command(first) && !d.right);
            assert(!d.command(left));
            if(cleared) assert(!d.command(clear));
            assert(!d.command(second) && d.right==known);
            assert(d.command(right)==(known ? left[2] : 0));
            assert(!d.command(bottom) && !d.right);
        }
    }
    d.command(first); d.command(left); d.command(bottom);
    assert(!d.command(second) && !d.right);
    left[5]^=4;
    d.command(first); d.command(left);
    assert(!d.command(second) && !d.right);
}
int main() {
    check_mono();
    check_streams();
    using namespace pica;
    static uint8_t target[64*64*4]{};
    cur.color=target; cur.color_bpp=4; cur.skip=false;
    cur.width=cur.height=64; cur.half_w=cur.half_h=32;
    cur.cull=2;
    for(int pass=0;pass<2;pass++) {
        Vertex a{},b{},c{};
        a.a[3]=b.a[3]=c.a[3]=1;
        b.a[0]=1; c.a[1]=1;
        queue_projection(a,b,c);
        batch.push_back({cur,std::move(triangles)});
        triangles.clear();
        IndexedModel model{};
        model.mode=0x8285;
        model.indices={0,1,2,2,1,3};
        model.program=[](const ShaderSetup&,const Vec4 *in,Vec4 *out,uint8_t*) {
            unsigned k=unsigned(in[0][0]);
            out[0]={{float(k&1),float(k>>1),-.5f,1.f}};
        };
        Vec4 in[4]{};
        ModelField fields[7];
        for(unsigned k=0;k<4;k++) in[k][0]=float(k);
        for(auto &f:fields) f={reinterpret_cast<const uint8_t*>(in),16,3,4};
        assert(model.capture(fields,0,4));
        model.vertexCount=4;
        assert(queue_model(std::move(model)));
    }
    assert(submit_tiles(0,batch.size(),nullptr));
    assert(submitted==1 && model_vertices==8);
    expand_model(batch[1]);
    assert(!batch[1].model && batch[1].tris.size()==2);
    project_fallback(batch[1]);
    assert(batch[1].tris.size()==2 && batch[1].tris[1].area!=0);
    batch.clear();
    IndexedModel shaded{};
    shaded.indices={0,1,2};
    auto vertices=std::make_shared<std::vector<Vertex>>(3);
    shaded.shaded=vertices;
    for(unsigned k=0;k<3;k++) {
        auto &v=(*vertices)[k];
        v.a[0]=k==1; v.a[1]=k==2; v.a[2]=-.5f; v.a[3]=1;
        v.a[TEX2]=float(k);
    }
    assert(queue_model(std::move(shaded)));
    assert(submit_tiles(0,batch.size(),nullptr) && submitted==2 && model_vertices==8);
    expand_model(batch[0]);
    assert(!batch[0].model && batch[0].tris.size()==1);
}
