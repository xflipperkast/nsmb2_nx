// Exercise a mixed draw list through the generated Switch packet builder.
#include "raster.cpp"
#include <cassert>
#include "mono.h"
void count_cpu(unsigned){abort();}
void count_merge(unsigned){}
static bool quad=false;
bool earlyTerrain(){return quad;}
void finish_draw(){}
namespace pica {
thread_local unsigned splitPass=0;
Rgba sample_texture(const Texture&,float,float){abort();}
std::atomic<unsigned> model_vertices{};
bool draw_fills_screen=false;
int draw_anchor=0;
float camera_zoom(){return 1.f;}
DrawGeom draw_geom{};
namespace gpu {
bool active(){ return false; }
void triangle(const Vertex&,const Vertex&,const Vertex&){ abort(); }
}
struct LightingState {};
unsigned pack_lights(const LightingState&,std::vector<uint32_t>& words){
    unsigned pos=words.size();
    words.push_back(0);
    return pos;
}
void fragment_lighting(const LightingState&,const float*,const float*,const Rgba*,Rgba&,Rgba&){ abort(); }
}
void sync_source(const void*,size_t){}
void count_projected(unsigned){}
void count_lighting(unsigned,unsigned){}
void count_indexed(unsigned){}
void pack_parallel(size_t n,const std::function<void(size_t,size_t)> &fn){fn(0,n);}
static unsigned submitted=0;
bool dispatch_tiles(std::vector<uint32_t> &w,const std::vector<uint32_t>&r,
                    const TextureSources &sources,uint8_t*,size_t,uint8_t*,size_t,unsigned n) {
    if(quad) {
        if(submitted==4)assert(n==100 && r.size()==12 && w[7]+300==w.size());
        else assert(submitted==5 && pica::splitPass==2 && n==10016 && r.size()==128 && w[7]+30048==w.size());
        assert(pica::splitPass && pica::intermediateLCD);
        ++submitted;
        return true;
    }
    if(submitted==6) {
        assert(n==1 && r.size()==4 && sources.ranges.size()==1);
        auto &stream=sources.ranges.front();
        auto base=r[2]+pica::IndexedModel::header;
        assert(stream.vertex && w[base]==r[2] && w[7]==base+15);
        for(unsigned j=0;j<7;j++) assert(base+w[base+1+j*2]/4==stream.start);
        assert(stream.start>=w[1]+256*416/2);
        assert(std::bit_cast<float>(stream.src[4*127])==127.f);
        ++submitted;
        return true;
    }
    if(submitted==3) {
        assert(n==2000 && r.size()==40 && w[7]+6000==w.size());
        assert(pica::splitPass && pica::intermediateLCD);
        ++submitted;
        return true;
    }
    if(submitted==2) {
        assert(w[2]==256 && w[3]==416 && w[7]+3==w.size());
        assert(w[0]>=w.size() && !(w[0]&15));
        assert(w[1]==w[0]+256*416/2);
        assert(w[1]+256*416/2<=sources.limit);
        ++submitted;
        return true;
    }
    if(submitted) {
        assert(n==1 && r.size()==4 && r[3]==0xe0000003u);
        unsigned g=r[2];
        assert(w[g]==r[0] && w[g+1]==r[1] && w[g+3]==g);
        assert(w[7]==g+5 && sources.ranges.size()==1);
        unsigned stream[72]{};
        assert(sources.stage(true,{},[&](unsigned a,unsigned b,const uint32_t *src) {
            assert(a==w[g+4] && b-a==72);
            memcpy(stream,src,sizeof stream);
        })==0);
        for(unsigned k=0;k<3;k++) {
            assert(w[w[7]+k]==k);
            assert(std::bit_cast<float>(stream[24*k+22])==float(k));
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
    // Different scene complexity changes spacing between the eye lists.
    second[1]+=0x150;
    d.command(first); d.command(left);
    assert(!d.command(second,right) && d.right);
    assert(d.command(right)==left[2]);
    d.command(first); d.command(left);
    assert(!d.command(second,left) && !d.right);
    d.reset();
    d.command(first); d.command(left); d.command(clear);
    assert(!d.command(second,bottom) && !d.right);
    d.reset();
    MonoDisplay dense;
    for(unsigned gap:{0x10000u,0x21870u,0x47000u}){
        second[1]=first[1]+gap;
        dense.command(first); dense.command(left);
        dense.command(second,bottom); assert(!dense.right);
        dense.command(bottom);
        dense.command(first); dense.command(left);
        dense.command(second); assert(!dense.right);
        assert(!dense.command(right));
        dense.command(first); dense.command(left);
        dense.command(second); assert(dense.right);
        assert(dense.command(right)==left[2]);
    }
    second[1]=first[1]+0x390;
    MonoDisplay varying;
    for(unsigned i=0;i<18;i++) {
        second[1]+=16;
        varying.command(first); varying.command(left);
        varying.command(second);
        assert(varying.predicted==(i>=16));
        assert(varying.command(right)==(i>=16 ? left[2] : 0));
        varying.command(bottom);
    }
    varying.command(first); varying.command(left); varying.command(clear);
    second[1]+=16;
    varying.command(second);
    assert(!varying.right);
    varying.command(right);
    varying.command(first); varying.command(left);
    varying.command(second,bottom);
    assert(!varying.right);
    varying.command(bottom);
    varying.command(first); varying.command(left);
    varying.command(second);
    assert(!varying.right);
    TopScanout fifo;
    auto put=[&](unsigned addr){ left[2]=addr; fifo.completed(left); };
    auto pop=[&]{ return fifo.next(0x1f001010,512,2); };
    put(0x1f000000); put(0x1f034000);
    assert(pop()==0x1f001010 && pop()==0x1f035010);
    assert(pop()==0 && pop()==0x1f001010);
    put(0x1f000000); put(0x1f034000); put(0x1f300000);
    assert(pop()==0x1f035010 && pop()==0x1f301010);
    put(0x1f034000);
    assert(fifo.next(0x1f000000,480,2)==0x1f000000 && !fifo.first);
    left[2]=0x1f000000;
    d.command(first); d.command(left); d.command(bottom);
    assert(!d.command(second) && !d.right);
    left[5]^=4;
    d.command(first); d.command(left);
    assert(!d.command(second) && !d.right);
}
#include "render_scale.h"
static void checkResolution() {
    static_assert(topScale==4);
    // Initial packets observed in the title, World 1, the pool and the
    // underwater room. Skip the title even if later draws include actors.
    SceneLayers title,map,pool,water;
    title.observe(6,9,1,true);
    title.observe(7,9,4,true);
    title.observe(8,0x2031,4,true);
    title.observe(31,0x80009,4,true);
    map.observe(37,0x80009,1,true);
    map.observe(38,0x80009,4,true);
    pool.observe(6,9,1,true);
    pool.observe(15,0x8000b,4,true);
    water.observe(6,9,1,true);
    water.observe(31,0x80009,4,true);
    assert(!title.wide(1) && title.wide(2));
    assert(map.wide(1) && pool.wide(1) && water.wide(1));
    assert(!map.wide(0) && !water.wide(0) && !SceneLayers{}.wide(1));
    std::vector<uint32_t> w(36),records={1,8,0,0,9,0,36,48};
    w[31]=3; w[34]=239; w[35]=319;
    assert(!upperView(w,records));
    w[35]=399;
    assert(upperView(w,records));
    w[31]=0;
    assert(upperView(w,records));
    w[31]=1;
    assert(!upperView(w,records));
    w[31]=3; records[6]=0;
    assert(!upperView(w,records));
}
int main() {
    checkResolution();
    check_mono();
    TextureSources src;
    std::vector<uint32_t> data(16384);
    auto p=reinterpret_cast<uint8_t*>(data.data());
    assert(!src.add(p+1,32768,1) && !src.add(p,2048,1));
    TextureSources medium;
    auto tile=medium.add(p,4096,1);
    assert(tile==0x400000-1024);
    assert(medium.stage(true,{},[](unsigned,unsigned,const uint32_t*){assert(false);})==4096);
    unsigned a=src.add(p,32768,1),b=src.add(p+32768,32768,2);
    assert(src.limit==b && b+8192==a && a+8192==0x400000);
    unsigned copied=0;
    auto copy=[&](unsigned i,unsigned j,const uint32_t *ptr) {
        assert(ptr==data.data()+(i>=a ? i-a : 8192+i-b));
        copied+=j-i;
    };
    assert(src.stage(true,{{50,100},{b,b+8},{b+4,b+15},{a+10,a+16}},copy)==65536-84);
    assert(copied==21 && src.stage(false,{},copy)==0 && copied==16405);
    // A vertex stream between textures must be copied in full, even
    // when the decoder needs only the two neighboring texture slices.
    auto v=src.add(p,96,0,true);
    auto c=src.add(p,32768,3);
    std::vector<unsigned> spans;
    src.stage(true,{{c,c+1},{b,b+3}},[&](unsigned i,unsigned j,const uint32_t *ptr){
        spans.push_back(i);
        spans.push_back(j);
        assert(ptr==data.data()+(i==b?8192:0));
    });
    assert((spans==std::vector<unsigned>{c,c+1,v,v+24,b,b+3}));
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
    auto &lcd=batch[0].st;
    static uint8_t rgb[256*416*2],z16[sizeof rgb];
    lcd.width=256; lcd.height=416;
    lcd.color=rgb; lcd.depth=z16;
    lcd.color_bpp=lcd.depth_bpp=2;
    assert(submit_tiles(0,1,&lcd) && submitted==3);
    expand_model(batch[0]);
    assert(!batch[0].model && batch[0].tris.size()==1);
    cur=batch[0].st;
    batch.clear();
    cur.light=std::make_shared<LightingState>();
    cur.lighting=true;
    cur.logic=3;
    // Once a successor is known, submit the first ten lit meshes.
    // Reaching the same threshold again must leave the tail intact.
    for(unsigned i=0;i<20;i++) {
        IndexedModel item{};
        item.shaded=vertices;
        for(unsigned j=0;j<600;j++) item.indices.push_back(j%3);
        assert(queue_model(std::move(item)));
        assert(batch.size()==(i<10 ? i+1 : i-9));
    }
    assert(submitted==4 && batch.size()==10 && !intermediateLCD);
    batch.clear();
    splitPass=0;
    quad=true;
    for(unsigned i=0;i<8;i++) {
        IndexedModel item{};
        item.shaded=vertices;
        unsigned length=i==2 ? 102 : 99;
        for(unsigned j=0;j<length;j++) item.indices.push_back(j%3);
        assert(queue_model(std::move(item)));
        assert(batch.size()==(i<3 ? i+1 : i-2));
    }
    assert(submitted==5 && !intermediateLCD);
    batch.clear();
    // A dense second group can start while the remaining models are
    // prepared. Do not submit a third intermediate pass.
    for(unsigned i=0;i<66;i++) {
        IndexedModel item{};
        item.shaded=vertices;
        for(unsigned j=0;j<939;j++) item.indices.push_back(j%3);
        assert(queue_model(std::move(item)));
        assert(batch.size()==(i<32 ? i+1 : i-31));
    }
    assert(submitted==6 && splitPass==2 && !intermediateLCD);
    batch.clear();
    quad=false;
    cur.lighting=false;
    IndexedModel raw{};
    raw.indices={0,1,127};
    Vec4 positions[128]{};
    for(unsigned i=0;i<128;i++) positions[i][0]=float(i);
    ModelField streams[7];
    for(auto &f:streams) f={reinterpret_cast<const uint8_t*>(positions),16,3,4};
    assert(raw.capture(streams,0,128));
    assert(queue_model(std::move(raw)));
    assert(submit_tiles(0,1,&cur) && submitted==7);
}
