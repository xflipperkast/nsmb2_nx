"""Host regression checks for the exact tile cache and display conversion."""
from pathlib import Path
import subprocess
import sys
import tempfile

from compile_tev import generate, stages, variants

src = Path("switch/deko.cpp").read_text()
cache = src[src.index("struct CachedBatch"):src.index('\n}\n\nextern "C" bool deko_start')]
tiles = Path("switch/tiles.inc").read_text()
combiner = tiles[tiles.index("static unsigned ui_combiner"):tiles.index("static bool eligible")]
textures = Path("switch/textures.inc").read_text()
entries = textures[textures.index("    struct Entry"):textures.index("    static unsigned used")]
lookup = textures[textures.index("            uint32_t key=len;"):textures.index("            unsigned stride=")]
pending = src[src.index("struct PendingDraw"):src.index("void count_indexed")]
sync = src[src.index("void sync_source"):src.index("// Swap ownership")]
video = Path("build/upstream/clockwork-master/runtime/src/video")
reference = (video / "pica.cpp").read_text()
reader = reference[reference.index("    void read(uint32_t index, Vec4"):reference.index("// ---- vertex shading")]
raster_src = (video / "raster.cpp").read_text()
internal = (video / "internal.h").read_text()
semantics = internal[internal.index("enum Semantic"):internal.index("// Vertex shader program")]
projection = raster_src[raster_src.index("struct ScreenVertex"):raster_src.index("void shade_pixel")]
geometry = raster_src[raster_src.index("struct Triangle"):raster_src.index("// scan-converts rows")]
lighting = tiles[tiles.index("struct LightingCache"):tiles.index("// Recover from an unsupported lighting state")]
raw = tiles[tiles.index("static void queue_projection"):tiles.index("// The light registers")]
test = r"""
#include <algorithm>
#include <bit>
#include <thread>
#include <cmath>
#include <cassert>
#include <memory>
#include <vector>
#include <unordered_map>
#include <cstdint>
#include <cstring>
#include "color.h"
namespace pica {
#include "transfer.inc"
}
unsigned reusedTiles;
""" + cache + combiner + r"""

// A single 8x8 tile, RGBA and depth, one texture, one lit triangle.
// Gap models changes to the number of preceding vertices in other tiles.
CachedBatch packet(unsigned gap) {
    CachedBatch b;
    auto &w=b.input;
    unsigned s=138+gap,x=s+27,d=x+16,t=d+29;
    w.resize(t+66);
    w[0]=10; w[1]=74; w[2]=8; w[3]=8; w[5]=4; w[6]=4;
    w[8]=t+64; w[9]=t+66;
    w[s]=1; w[s+12]=1; w[d]=x;
    w[t]=s; w[t+1]=d; w[t+64]=t; w[t+65]=t;
    b.records={x,d,0,0,s,d,t,t+64};
    b.color.resize(256,123);
    b.depth.resize(256,99);
    return b;
}

""" + pending + r"""
static int waits;
void finish_draw() { ++waits; pending={}; }
""" + sync + r"""
void test_dependencies() {
    uint8_t bytes[128]{};
    pending={bytes+16,bytes+64,16,32};
    sync_source(bytes,16);
    sync_source(bytes+32,32);
    sync_source(bytes+96,32);
    assert(!waits);
    sync_source(bytes+95,2);
    assert(waits==1);
    pending={bytes+16,nullptr,16,0};
    sync_source(bytes+15,2);
    assert(waits==2);
    sync_source(bytes+16,16);
    assert(waits==2);
}

""" + Path("switch/graphics.inc").read_text().split("// The last attribute is an instance constant")[0] + r"""
namespace mesh_test {
struct Vec4 { float v[4]; float &operator[](unsigned i){return v[i];} };
struct Vertex { Vec4 pos; };
struct { Vec4 f[96]; unsigned char i[4][4]; unsigned short b; } vs;
struct OutputMap { unsigned char src[28],dst[28],used; };
struct AttrSource { unsigned char *data; unsigned stride,type,count; };
extern Vec4 fixed_attr[12];
unsigned load16(const uint8_t *p){return unsigned(p[0])|(unsigned(p[1])<<8);}
struct VertexLoader {
    AttrSource attrs[12];
    unsigned attr_count,fixed_mask;
""" + reader + r"""
#include "vertex_feed.inc"
void check_feed() {
    unsigned char data[256];
    for(unsigned i=0;i<256;i++) data[i]=i*137;
    for(unsigned type=0;type<4;type++) for(unsigned width=1;width<=4;width++) {
        VertexLoader l{};
        l.attr_count=4;
        l.fixed_mask=2;
        l.attrs[0]=l.attrs[1]=l.attrs[3]={data+1,19,type,width};
        fixed_attr[1].v[1]=3;
        for(unsigned map:{0x3210u,0x3000u,0x0001u,0x3f01u}) {
            VertexFeed feed(l,4,map);
            for(unsigned k=0;k<12;k++) {
                Vec4 attrs[16]{},expected[16]{};
                l.read(k,attrs);
                for(unsigned j=0;j<4;j++) expected[(map>>(4*j))&15]=attrs[j];
                feed.read(k);
                assert(!memcmp(expected,feed.in,sizeof expected));
            }
        }
        fixed_attr[1]={};
    }
}
enum { VS_INPUT_CONFIG,VS_INPUT_MAP_LO,VS_INPUT_MAP_HI };
unsigned regs[3],native;
Vec4 fixed_attr[12];
unsigned attr_type_size(unsigned){return 1;}
unsigned fingerprint(const void*,size_t,unsigned){return 0;} // force collisions
#include "geometry.inc"
void check() {
    unsigned char data[256]{};
    VertexLoader l{};
    l.attr_count=2;
    l.attrs[0]={data,4,0,3};
    regs[0]=1;
    OutputMap m{};
    m.used=1;
    std::vector<uint32_t> indices;
    for(unsigned i=0;i<64;i++) indices.push_back(i);
    auto miss=[&] {
        auto slot=match_mesh(l,m,indices);
        assert(slot && slot->vertices->empty());
        slot->vertices->resize(64);
        uint8_t reads[3][128]{};
        reads[2][95]=1;
        reads[1][5]=1;
        reads[0][0]=1;
        slot->record(reads);
        assert(match_mesh(l,m,indices)->vertices->size()==64);
    };
    miss();
    data[255]=8; // padding
    assert(match_mesh(l,m,indices)->vertices->size()==64);
    data[254]=9; miss();
    std::swap(indices[0],indices.back()); miss();
    native++; miss();
    vs.f[94].v[3]=1;
    assert(match_mesh(l,m,indices)->vertices->size()==64);
    vs.f[95].v[3]=1; miss();
    vs.f[5].v[1]=1; miss();
    vs.f[0].v[2]=1; miss();
    vs.f[0].v[2]=0;
    assert(match_mesh(l,m,indices)->vertices->size()==64);
    vs.b++; miss();
    fixed_attr[1].v[0]=1; miss();
    m.dst[0]++; miss();
    regs[1]++; miss();
    for(unsigned i=0;i<1500;i++) { vs.b++; miss(); }
    indices.resize(31);
    assert(!match_mesh(l,m,indices));
}
}
static void check_clear() {
    // One cached texture, a shared decode input, a draw, then a short texture.
    std::vector<uint32_t> records{64,512,0,0, 540,900,0,0, 12,24,910,940, 950,981,0,0};
    for(bool sampled:{false,true}) {
        std::vector<std::pair<unsigned,unsigned>> needed{{540,900},{540,900},{550,600}};
        std::vector<int> writes(1024);
        auto copied=stage_ranges(records,32,1024,sampled,needed,[&](size_t a,size_t b){
            for(size_t i=a;i<b;i++) writes.at(i)++;
        });
        assert(copied==(sampled?448*4:0));
        for(unsigned i=0;i<1024;i++)
            assert(writes[i]==int(i>=32 && !(sampled && i>=64 && i<512)));
    }
    for(bool sampled:{false,true}) {
        std::vector<std::pair<unsigned,unsigned>> needed{
            {490,512},{64,96},{100,112},{80,104},{630,660},{620,640},{954,958}};
        std::vector<unsigned> writes(1024);
        auto saved=stage_ranges(records,32,1024,sampled,needed,[&](size_t a,size_t b){
            for(size_t i=a;i<b;i++) writes.at(i)++;
        });
        assert(saved==(sampled?(490-112+620-540+900-660)*4:0));
        for(unsigned i=0;i<1024;i++) {
            bool gap=(112<=i && i<490)||(540<=i && i<620)||(660<=i && i<900);
            assert(writes[i]==unsigned(i>=32 && !(sampled && gap)));
        }
    }
    {
        std::vector<uint32_t> w(268),records={10,0,50,242};
        w[2]=256; w[3]=416; w[7]=256;
        w[12]=w[14]=1; w[17]=15; w[18]=0x01010000;
        w[32]=3; w[35]=239; w[36]=399;
        unsigned r=3840,b=6400<<16,a=294,c=b+2162;
        unsigned xy[]={a,c,b,a,b,0,r,r+b,c,r,c,a};
        for(unsigned j=0;j<12;j++){
            unsigned t=50+48*(j/3);
            w[t]=10; w[t+3+j%3]=xy[j]; w[256+j]=4*t+j%3;
        }
        assert(replacesView(w,records));
        for(unsigned i:{12u,14u,17u,18u,26u,32u,35u,36u,52u,54u,101u}) {
            w[i]^=1; assert(!replacesView(w,records)); w[i]^=1;
        }
        w.resize(310);
        w[10]=(9u<<10)|1; w[18]=0x76760000;
        w[270]=36; w[273]=12; w[274]=w[275]=2;
        w[295]=0x33; w[296]=0xff; w[297]=0x11;
        unsigned l=6217u<<16,h=r+(183u<<16);
        unsigned rotated[]={r,h,l,r,l,0,b,l,h,b,h,r+b};
        for(unsigned j=0;j<12;j++) {
            unsigned t=50+48*(j/3),v=t+6+13*(j%3);
            w[t+1]=270; w[t+3+j%3]=rotated[j];
            w[v+1]=w[v+5]=0x3f800000;
        }
        assert(replacesView(w,records));
        for(unsigned i:{10u,18u,57u,61u,102u,231u,270u,273u,274u,295u,297u}) {
            unsigned old=w[i]; w[i]=0; assert(!replacesView(w,records)); w[i]=old;
        }
        records[3]|=1u<<31;
        assert(!replacesView(w,records));
    }
    for(unsigned bpp:{2u,3u,4u}) {
        std::vector<uint32_t> w(136);
        w[0]=8; w[1]=72; w[2]=w[3]=8; w[5]=w[6]=bpp; w[7]=136;
        auto p=reinterpret_cast<unsigned char*>(w.data()+8);
        for(unsigned i=0;i<64*bpp;i++) p[i]=i%bpp;
        assert(clear_planes(w)==3);
        p[64*bpp-1]^=1;
        assert(clear_planes(w)==2);
        w[72]^=1;
        assert(!clear_planes(w));
        w[6]=0;
        p[64*bpp-1]^=1;
        assert(clear_planes(w)==1);
        w[7]=0;
        assert(!clear_planes(w));
    }
}
namespace projection_test {
using pica::Rgba;
unsigned rgba_word(Rgba c) { return c.r; }
void fragment_lighting(int light,const float *q,const float *view,const Rgba*,Rgba &a,Rgba &b) {
    a.r=light+int(q[0]); b.r=int(view[2]);
}
int light=9;
struct State {
    bool lighting=true;
    int *light=&projection_test::light;
    unsigned cull=0, scissor=0, width=400, height=240;
    int sx0=0,sx1=0,sy0=0,sy1=0;
    float half_w=180,half_h=100,vx=5,vy=9,depth_offset=.8f,depth_scale=.4f;
} cur;
""" + semantics + projection + geometry + raw + lighting + r"""
void check() {
    LightingCache lights;
    ScreenVertex sv{};
    sv.inv_w=.5f; sv.attr[11]=2; sv.attr[17]=3;
    unsigned a,b;
    assert(!lights.lookup(sv,a,b,cur) && a==13 && b==6);
    a=b=0;
    assert(lights.lookup(sv,a,b,cur) && a==13 && b==6);
    sv.attr[17]=4;
    assert(!lights.lookup(sv,a,b,cur) && b==8);
    sv.inv_w=1;
    assert(!lights.lookup(sv,a,b,cur) && a==11 && b==4);
    light=20;
    LightingCache next;
    assert(!next.lookup(sv,a,b,cur) && a==22);
    Vertex v[3]{};
    for(int i=0;i<3;i++) {
        for(int j=0;j<24;j++) v[i].a[j]=float(i+j)/32;
        v[i].a[0]=(i==1)?.6f:-.5f;
        v[i].a[1]=(i==2)?.6f:-.5f;
        v[i].a[2]=-.2f;
        v[i].a[3]=1.f+i;
    }
    cur.cull=1;
    queue_projection(v[0],v[1],v[2]);
    assert(triangles.empty());
    cur.cull=2;
    queue_projection(v[0],v[1],v[2]);
    assert(triangles.size()==1 && triangles[0].area==0);
    for(unsigned mode:{0u,1u,2u}) {
        bool lit=mode!=0;
        cur.lighting=lit;
        unsigned stride=mode==2?69:lit?54:48, n=269;
        std::vector<Triangle> mesh(n,triangles[0]);
        for(unsigned j=0;j<n;j++) {
            mesh[j].area=j%2;
            mesh[j].x[1]=j;
            mesh[j].v[1].z=float(j);
        }
        std::vector<uint32_t> one(32+n*(stride+3),0);
        one[7]=32+n*stride;
        one[9+12]=mode;
        auto parallel=one;
        PackJob all{&cur,mesh.data(),n,32,0,9,10,11};
        assert(all.write(one));
        auto part=[&](unsigned start,unsigned len) {
            PackJob job{&cur,mesh.data()+start,len,32+stride*start,start,9,10,11};
            assert(job.write(parallel));
        };
        std::thread a(part,0,128),b(part,128,128);
        part(256,n-256);
        a.join(); b.join();
        assert(one==parallel);
        if(mode==2) {
            assert(all.lightCalls==0);
            for(unsigned k=0;k<2;k++) for(unsigned j=0;j<3;j++)
                assert(!memcmp(one.data()+32+k*stride+48+7*j,mesh[k].v[j].attr+11,28));
        }
        auto idx=one.data()+one[7];
        assert(idx[0]==128 && idx[3]==(32+stride)*4);
        assert(idx[6]==idx[0] && idx[7]!=idx[1]);
        mesh[2].v[0].attr[4]+=1;
        mesh[2].v[2].attr[14]+=1;
        assert(all.write(one));
        assert(idx[6]!=idx[0] && (idx[8]!=idx[2])==lit);
        mesh[1].x[1]=16001;
        assert(!all.write(one));
    }
    Draw d{cur,triangles};
    project_fallback(d);
    assert(d.tris.size()==1 && d.tris[0].area>0);
    for(int i=0;i<3;i++) {
        auto expected=project(v[i]);
        auto actual=d.tris[0].v[i];
        assert(!memcmp(&expected,&actual,sizeof actual));
    }
}
}

""" + textures[textures.index("template<class Emit>"):textures.index("static std::atomic<unsigned> sampledDraws")] + r"""
static void test_textures() {
    for(unsigned step:{8u,16u,32u,48u,64u}) {
        std::vector<uint32_t> current(72*step,123),previous=current;
        std::vector<unsigned> changed;
        current[31*step+1]++; current[32*step]++; current.back()++;
        auto update=[&] { return emit_updates(current.data(),previous.data(),current.size(),64,72,
            [&](unsigned x,unsigned y){changed.push_back(x/8+64-y);}); };
        assert(update()==69 && previous==current);
        assert((changed==std::vector<unsigned>{31,32,71}));
        assert(update()==72 && changed.size()==3);
    }
    for(unsigned step:{8u,16u,32u,48u,64u}) {
        std::vector<uint32_t> current(step*6,42),previous=current;
        std::vector<unsigned> positions;
        auto update=[&](uint32_t *p) {
            positions.clear();
            return emit_updates(current.data(),p,current.size(),16,24,
                [&](unsigned x,unsigned y){positions.push_back(x+y*16);});
        };
        assert(update(nullptr)==0 && positions.size()==6);
        assert(update(previous.data())==6 && positions.empty());
        current[step-1]++;
        current[3*step]++;
        current.back()++;
        assert(update(previous.data())==3);
        assert((positions==std::vector<unsigned>{256,136,8}));
        assert(previous==current && update(previous.data())==6);
    }
""" + entries + r"""
    std::vector<uint32_t> source(64,123);
    unsigned t[4]={0,8,8,0};
    auto find=[&]() {
        auto src=source.data();
        unsigned len=source.size(),width=t[1],height=t[2];
""" + lookup + r"""
        if(!hit) cache.emplace(key,Entry{0,width,height,t[3],source});
        return hit!=nullptr;
    };
    assert(!find() && find());
    // Word 1 is outside the 16-word fingerprint. Force a hash collision.
    source[1]++;
    assert(!find() && find());
    source[1]--;
    assert(find());
    t[3]=13;
    assert(!find() && find());
    t[1]=16;
    assert(!find() && find());
    t[2]=16;
    assert(!find() && find());
}

// GENERATED_TEV_TEST

int main() {
    {
        unsigned a[27]{},b[27]{};
        assert(sameSamplers(a,b) && samePipeline(a,b));
        b[4]=1;
        assert(!samePipeline(a,b) && sameSamplers(a,b));
        a[0]=b[0]=32;
        assert(!sameSamplers(a,b));
        b[4]=0; b[12]=64;
        assert(!samePipeline(a,b));
        a[12]=32;
        assert(samePipeline(a,b));
        b[22]=3;
        assert(!samePipeline(a,b));
    }
    test_signatures();
    test_dependencies();
    mesh_test::check_feed();
    mesh_test::check();
    check_clear();
    projection_test::check();
    test_textures();
    // Test the generated render target conversion at the PICA/GX boundary.
    using namespace pica;
    for(unsigned id=0;id<=4;id++) {
        struct { unsigned color_format; } cur{};
        constexpr unsigned COLOR_FORMAT=0;
        unsigned regs[]={id<<16};
        // GENERATED_TARGET_FORMAT
        unsigned expected[]={FB_RGBA8,FB_RGB8,FB_RGB5A1,FB_RGB565,FB_RGBA4};
        assert(cur.color_format==expected[id]);
        if(id==3) {
            uint8_t bytes[2];
            fb_encode(cur.color_format,{0,4,0,255},bytes);
            assert(load16(bytes)==0x20);
            auto color=fb_decode(FB_RGB565,bytes);
            assert(color.g==4 && color.b==0);
        }
    }
    // The three UI operations differ in alpha and color inversion.
    unsigned stages[30]={};
    stages[5]=stages[10]=stages[22]=stages[26]=0xff;
    stages[18]=stages[28]=0x11;
    stages[23]=0x88;
    for(unsigned mode=1;mode<=3;mode++) {
        stages[15]=mode==1?0xee:mode==2?0x133:0x33;
        stages[16]=mode==1?0x1133:0xee;
        stages[20]=mode==1?0xee:mode==2?0x1033:0x1133;
        stages[21]=mode==1?0x33:0xee;
        assert(ui_combiner(stages)==mode);
        for(unsigned i:{5,8,10,13,15,16,18,20,21,22,23,25,26,28}) {
            stages[i]^=0x1000;
            assert(!ui_combiner(stages));
            stages[i]^=0x1000;
        }
    }
    // Each workgroup exports 64 RGB8 samples in exactly 48 aligned writes.
    uint32_t src[64], dst[48];
    for(unsigned i=0;i<64;i++) src[i]=(i*0x1234567u)^0xa5a5a5a5u;
    for(unsigned i=0;i<48;i++) {
        unsigned j=i*4/3, bits=(i%3)*8;
        dst[i]=((src[j]&0xffffffu)>>bits)|(src[j+1]<<(24-bits));
    }
    for(unsigned i=0;i<64;i++)
        assert(!memcmp(reinterpret_cast<uint8_t*>(dst)+3*i,src+i,3));
    auto old=packet(0);
    for(unsigned gap: {0u,58u,640u}) {
        auto b=packet(gap);
        auto check=[&](bool hit) {
            Words result=b.input;
            restore_tiles(old,b.input,b.records,result.data());
            assert((result[8]>>31)==hit);
            if(hit) {
                assert(!memcmp(result.data()+10,old.color.data(),256));
                assert(!memcmp(result.data()+74,old.depth.data(),256));
            } else assert(result==b.input);
        };
        check(true);
        for(unsigned i=10;i<b.input[8];++i) {
            if(i>=138 && i<138+gap) continue;
            unsigned s=138+gap,t=s+72;
            if(i==s+43 || i==s+51 || i==s+59 || i==t || i==t+1) continue;
            b.input[i]^=1;
            check(false);
            b.input[i]^=1;
        }
    }
    for(bool flip:{false,true}) {
        unsigned pitch=256,w=240,h=320;
        std::vector<uint8_t> in(pitch*416*2),out(w*h*2);
        for(unsigned i=0;i<in.size();++i) in[i]=(i*37+i/131)%256;
        untile16(in.data(),out.data(),pitch,w,h,flip);
        for(unsigned y=0;y<h;y++) for(unsigned x=0;x<w;x++)
            assert(load16(out.data()+2*((flip?h-1-y:y)*w+x))==
                   load16(in.data()+2*tiled_index(x,y,pitch)));
    }
    void (*fn[])(const uint8_t*,uint8_t*,unsigned,unsigned,bool)={to_rgb<0>,to_rgb<1>,to_rgb<2>,to_rgb<3>,to_rgb<4>};
    for(unsigned fmt=0;fmt<5;++fmt) for(bool flip:{false,true}) {
        unsigned w=240,h=400;
        std::vector<uint8_t> in(w*h*fb_bpp(fmt)),out(w*h*3),ref(w*h*3);
        for(unsigned i=0;i<in.size();++i) in[i]=(i*37+i/131)%256;
        fn[fmt](in.data(),out.data(),w,h,flip);
        for(unsigned y=0;y<h;y++) for(unsigned x=0;x<w;x++) {
            auto c=fb_decode(fmt,in.data()+tiled_index(x,y,w)*fb_bpp(fmt));
            fb_encode(FB_RGB8,c,ref.data()+((flip?h-1-y:y)*w+x)*3);
        }
        assert(ref==out);
    }
}
"""
display = Path("switch/display.cpp").read_text()
blit = "static const uint32_t *hdTop;\n"+display[display.index("template<bool doublePixels>"):display.index("static void displayScreen(")]
test = test.replace("int main() {", blit + r"""
int main() {
    for(bool hd:{false,true}) {
        std::vector<uint32_t> frame(1280*768), upper(832*480), lower(320*240);
        for(unsigned i=0;i<upper.size();i++) upper[i]=i+1;
        for(unsigned i=0;i<lower.size();i++) lower[i]=~i;
        auto dst=reinterpret_cast<uint8_t*>(frame.data());
        if(hd) blit<false>(dst,5120,40,120,upper.data(),832,800,480);
        else blit<true>(dst,5120,40,120,upper.data(),400,800,480);
        blit<false>(dst,5120,880,240,lower.data(),320,320,240);
        for(unsigned y=0;y<768;y++) for(unsigned x=0;x<1280;x++) {
            unsigned off=((y/128)*80+x/16)*2048+(y/8%16)*128+
                         x/8%2*64+y/2%4*16+x/4%2*8+y%2*4+x%4;
            unsigned expected=0;
            if(x>=40 && x<840 && y>=120 && y<600)
                expected=upper[hd ? (y-120)*832+x-40 : (y-120)/2*400+(x-40)/2];
            if(x>=880 && x<1200 && y>=240 && y<480)
                expected=lower[(y-240)*320+x-880];
            assert(frame[off]==expected);
        }
        hdTop=upper.data();
        wideBlit(dst,5120);
        for(unsigned y=0;y<720;y++) for(unsigned x=0;x<1280;x++) {
            unsigned off=((y/128)*80+x/16)*2048+(y/8%16)*128+
                         x/8%2*64+y/2%4*16+x/4%2*8+y%2*4+x%4;
            assert(frame[off]==upper[((2*y+1)*480/1440)*832+(2*x+1)*800/2560]);
        }
    }
""")
with tempfile.TemporaryDirectory() as tmp:
    patterns = [tuple(int(x,16) for x in line.split()) for line in
                Path("switch/tev.txt").read_text().splitlines() if line.strip()]
    generate(patterns, Path(tmp))
    checks = [(Path(tmp) / "tev.inc").read_text(), "void test_signatures() {"]
    ids, _ = stages(patterns)
    for words, mode in zip(patterns, ids):
        packet = [x for i in range(0,len(words),4) for x in (*words[i:i+4], 123)]
        checks.append("{ unsigned p[]={" + ",".join(map(str,packet)) + "};")
        checks.append(f"assert(tev_mode(p,{len(words)//4})=={mode});")
        checks.append(f"p[0]^=0x80000000u; assert(!tev_mode(p,{len(words)//4})); }}")
    for mode in (1, 3, 4, 11, 46):
        prefix = tuple(int(x,16) for x in "2003 e4 ee 18 600f e3 33 10 ff d3 33 20".split())
        if mode==46: prefix = prefix[:8]
        words = prefix + patterns[mode-1][len(prefix):]
        packet = [x for i in range(0,24,4) for x in (*words[i:i+4], 456)]
        checks.append("{ unsigned p[]={" + ",".join(map(str,packet)) + "};")
        checks.append(f"assert(overlay_mode(p,6)=={mode}); assert(!overlay_mode(p,5));")
        # A stale buffer write only matters to suffixes that read the buffer.
        expected = "!" if mode in (11,46) else ""
        checks.append("p[8]|=0x1000; assert("+expected+"overlay_mode(p,6)); }")
    # 3-1 water uses stage 1 to replace the entire previous color.
    words = patterns[173]
    packet = [x for i in range(0,24,4) for x in (*words[i:i+4], 456)]
    checks.append("{ unsigned p[]={" + ",".join(map(str,packet)) + "};")
    checks.append("p[0]=33; assert(overlay_mode(p,6)); p[3]|=0x2000; assert(!overlay_mode(p,6)); }")
    for mode, flags, index in variants(patterns):
        checks.append(f"assert(compact_mode({mode},{flags})=={index+1});")
        checks.append(f"assert(compact_mode({mode},{flags ^ 0x10000})=={mode+len(patterns)});")
    checks.append("}")
    test = test.replace("// GENERATED_TEV_TEST", "\n".join(checks))
    exe = Path(tmp) / "test"
    subprocess.run([sys.executable, "switch/prepare_video.py",
                    "build/upstream/clockwork-master/runtime/src", tmp], check=True)
    pica = (Path(tmp) / "pica.cpp").read_text()
    mask = pica[pica.index("clip[k]=unsigned"):pica.index(";",pica.index("clip[k]=unsigned"))+1]
    planes = raster_src[raster_src.index("float plane_distance("):raster_src.index("void latch_output_merger()")]
    test = test.replace("void check() {\n    LightingCache lights;", planes + """
void check() {
    float edge[]={-INFINITY,-2.f,-1.f,-1.e-5f,-0.f,0.f,1.e-5f,1.f,2.f,INFINITY,NAN};
    for(float x:edge) for(float y:edge) for(float z:edge) for(float w:edge) {
        Vertex a{};
        a.a[0]=x; a.a[1]=y; a.a[2]=z; a.a[3]=w;
        auto p=a.a;
        unsigned char clip[1];
        unsigned k=0;
        """ + mask + """
        for(int i=0;i<7;i++) assert(((clip[0]>>i)&1)==!(plane_distance(a,i,1.f)>=0));
    }
    LightingCache lights;""")
    # Compare emitted triangles and residual assembler state for every
    # list alignment, including a partial triangle from the preceding draw.
    assembler = pica[pica.index("struct Assembler {"):pica.index("} assembler;")+12]
    loop = pica[pica.index("        auto vertex_at="):pica.index("        }\n        if (!shaded.empty())")]
    test += r"""
namespace assembly_test {
enum { PRIMITIVE_CONFIG };
unsigned regs[1]{};
using Vertex=unsigned;
bool deferring=false;
int draw_log_state=0;
bool wideCandidate=false;
bool start_mesh(unsigned) {return true;}
unsigned clip[20]{};
std::vector<unsigned> stream;
void emit_triangle(unsigned a,unsigned b,unsigned c) {
    stream.insert(stream.end(),{a,b,c});
}
void mesh_triangle(unsigned a,unsigned b,unsigned c,unsigned) { emit_triangle(a,b,c); }
""" + assembler + r"""
void check() {
    unsigned shaded[20],slot[20];
    for(unsigned i=0;i<20;i++) shaded[i]=100+i,slot[i]=19-i;
    auto index_at=[](unsigned i){ return i%7; };
    for(unsigned mode=0;mode<4;mode++)
    for(unsigned prior=0;prior<=5;prior++)
    for(unsigned n=0;n<20;n++) {
        regs[0]=mode<<8;
        assembler.reset();
        for(unsigned j=0;j<prior;j++) assembler.push(30+j);
        auto start=assembler;
        stream.clear();
        for(unsigned j=0;j<n;j++) assembler.push(shaded[slot[index_at(j)]]);
        for(unsigned j=0;j<3;j++) assembler.push(50+j);
        auto expected=stream;
        stream.clear();
        assembler=start;
""" + loop + r"""
        for(unsigned j=0;j<3;j++) assembler.push(50+j);
        assert(expected==stream);
    }
}
}
"""
    test = test.replace("    mesh_test::check();", "    assembly_test::check(); mesh_test::check();")
    test = test.replace("namespace mesh_test {", "namespace assembly_test { void check(); }\nnamespace mesh_test {")
    # Replay the generated small draw loop with index collisions, repeated
    # indices and new transforms. Reusing an old draw's result must fail.
    begin = pica.index("        struct Entry { uint32_t index; Vertex v; };")
    short_loop = pica[begin:pica.index("        if(native) {", begin)]
    test += r"""
namespace short_draw_test {
struct Vertex { float a[4]; };
constexpr unsigned POS=0;
void check() {
    struct Stream {
        std::vector<unsigned> seen;
        void push(Vertex v) { seen.push_back(unsigned(v.a[3])); }
    } assembler;
    for(unsigned frame=1;frame<=8;frame++) for(bool indexed:{false,true}) {
        unsigned n=511;
        float w=0;
        assembler.seen.clear();
        auto index_at=[&](unsigned i) {
            unsigned keys[]={0,0,255,255,256,256,0,511,65535,63,64,127,128,191,192};
            return indexed ? keys[i%15] : i;
        };
        auto small_vertex=[&](unsigned i) { return Vertex{{0,0,0,float(i+frame)}}; };
""" + short_loop + r"""
        assert(assembler.seen.size()==n && w==index_at(n-1)+frame);
        for(unsigned i=0;i<n;++i) assert(assembler.seen[i]==index_at(i)+frame);
    }
}
}
"""
    test = test.replace("    assembly_test::check();", "    short_draw_test::check(); assembly_test::check();")
    test = "namespace short_draw_test { void check(); }\n" + test
    workers = pica[pica.index("class Workers {"):pica.index("Workers *active_pool")]
    worker_test = r"""
#include <algorithm>
#include <cassert>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>
#include <atomic>
static std::atomic<bool> blockWorkers{true};
void nx_vertex_core(int) {
    while(blockWorkers.load()) std::this_thread::yield();
}
""" + workers + r"""
int main() {
    for(unsigned cycle=0;cycle<16;cycle++) {
        Workers pool;
        if(!cycle) {
            // Neither worker can claim a slice yet. The caller must
            // finish all three slices without leaving a stale job.
            unsigned visited=0;
            pool.run(511,[&](size_t a,size_t b) { visited+=b-a; });
            assert(visited==511);
            blockWorkers=false;
        }
        for(unsigned n=256;n<512;n++) {
            std::vector<unsigned> visits(n);
            pool.run(n,[&](size_t a,size_t b) {
                for(auto i=a;i<b;i++) visits.at(i)++;
            });
            for(auto v:visits) assert(v==1);
        }
        pool.stop();
    }
}
"""
    subprocess.run(["g++", "-std=c++20", "-pthread", "-O2", "-x", "c++", "-", "-o",
                    str(exe)], input=worker_test, text=True, check=True)
    subprocess.run([exe], check=True, timeout=30)
    print("4096 vertex batches and 16 worker shutdowns passed")
    # Compare multiword port writes with the runtime's register handler.
    uniforms = reference[reference.index("uint32_t float_buffer"):reference.index("// ---- vertex loading")]
    writer = reference[reference.index("int write(uint32_t id"):reference.index("uint32_t byte_mask(")]
    ports = r"""
#include <algorithm>
#include <cassert>
#include <random>
#include "internal.h"
namespace pica {
uint32_t regs[REG_COUNT],lighting_lut[24][256],fog_lut[128],lighting_lut_version;
ShaderSetup vs;
struct { void reset() {abort();} } assembler;
void draw(bool) {abort();}
void write_fixed_attr(uint32_t) {abort();}
""" + uniforms + writer + r"""
#include "command_burst.inc"
void check_ports() {
    std::mt19937 rnd(11);
    uint32_t values[2050];
    for(auto port:{VS_CODE_DATA,VS_SWIZZLE_DATA,VS_FLOAT_DATA,FOG_LUT_DATA,LIGHTING_LUT_DATA})
    for(unsigned iter=0;iter<128;iter++) {
        unsigned n=4+rnd()%2044;
        for(auto &v:values) v=rnd();
        uint32_t at=rnd()|0x80000000u;
        uint32_t reg=port+(rnd()&7);
        auto run=[&](bool burst) {
            memset(regs,0,sizeof regs); memset(&vs,0,sizeof vs);
            memset(lighting_lut,0,sizeof lighting_lut); memset(fog_lut,0,sizeof fog_lut);
            float_words=0; lighting_lut_version=0;
            regs[VS_FLOAT_INDEX]=regs[VS_CODE_INDEX]=regs[VS_SWIZZLE_INDEX]=regs[FOG_LUT_INDEX]=at;
            regs[LIGHTING_LUT_INDEX]=at%(24*256);
            for(unsigned i=0;i<1+iter%4;i++) write(reg,values[i],~0u);
            if(burst) assert(write_burst(reg,values,n));
            else for(unsigned i=0;i<n;i++) write(reg,values[i],~0u);
            // Complete any partial float, exposing stale buffered words.
            for(unsigned i=0;i<4;i++) write(reg,i,~0u);
        };
        run(false);
        auto expected=vs;
        uint32_t lut[24][256],fog[128],ports[REG_COUNT];
        memcpy(lut,lighting_lut,sizeof lut); memcpy(fog,fog_lut,sizeof fog); memcpy(ports,regs,sizeof ports);
        auto version=lighting_lut_version;
        run(true);
        assert(!memcmp(&expected,&vs,sizeof vs) && !memcmp(lut,lighting_lut,sizeof lut));
        assert(!memcmp(fog,fog_lut,sizeof fog) && !memcmp(ports,regs,sizeof ports));
        assert(version==lighting_lut_version);
    }
}
}
int main() { pica::check_ports(); }
"""
    subprocess.run(["g++", "-std=c++20", "-O2", "-Iswitch", "-I"+str(video),
                    "-x", "c++", "-", "-o", str(exe)], input=ports, text=True, check=True)
    subprocess.run([exe], check=True)
    print("640 register upload comparisons passed")
    raster = (Path(tmp) / "raster.cpp").read_text()
    start = raster.index("cur.color_format = (regs[COLOR_FORMAT]")
    end = raster.index("cur.depth_format =",start)
    test = test.replace("// GENERATED_TARGET_FORMAT",raster[start:end])
    subprocess.run(["g++", "-std=c++20", "-O2", "-Iswitch",
                    "-Ibuild/upstream/clockwork-master/runtime/src/video",
                    "-x", "c++", "-", "-o", str(exe)], input=test, text=True, check=True)
    subprocess.run([exe], check=True)
    print("Clip masks, parallel packet assembly, projection, mesh reuse, clear detection, readback dependencies, render target formats, combiner selection, texture collisions, tile cache, packed writes and display transfers passed")
