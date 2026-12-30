"""Host regression checks for the exact tile cache and display conversion."""
from pathlib import Path
import subprocess
import sys
import tempfile

from compile_tev import generate, stages

src = Path("switch/deko.cpp").read_text()
cache = src[src.index("struct CachedBatch"):src.index('\n}\n\nextern "C" bool deko_start')]
tiles = Path("switch/tiles.inc").read_text()
combiner = tiles[tiles.index("static unsigned ui_combiner"):tiles.index("static bool eligible")]
textures = Path("switch/textures.inc").read_text()
entries = textures[textures.index("    struct Entry"):textures.index("    static unsigned used")]
lookup = textures[textures.index("            uint32_t key=len;"):textures.index("            unsigned stride=")]
pending = src[src.index("struct PendingDraw"):src.index("void count_projected")]
sync = src[src.index("void sync_source"):src.index("bool dispatch_tiles")]
video = Path("build/upstream/clockwork-master/runtime/src/video")
raster_src = (video / "raster.cpp").read_text()
internal = (video / "internal.h").read_text()
semantics = internal[internal.index("enum Semantic"):internal.index("// Vertex shader program")]
projection = raster_src[raster_src.index("struct ScreenVertex"):raster_src.index("void shade_pixel")]
geometry = raster_src[raster_src.index("struct Triangle"):raster_src.index("// scan-converts rows")]
lighting = tiles[tiles.index("struct LightingCache"):tiles.index("static bool submit_tiles")]
raw = tiles[tiles.index("static void queue_projection"):tiles.index("// The light registers")]
test = r"""
#include <algorithm>
#include <bit>
#include <cmath>
#include <cassert>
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

""" + Path("switch/graphics.inc").read_text().split("// Render in the PICA")[0] + r"""
namespace mesh_test {
struct Vec4 { float v[4]; };
struct Vertex { Vec4 pos; };
struct { Vec4 f[96]; unsigned char i[4][4]; unsigned short b; } vs;
struct OutputMap { unsigned char src[28],dst[28],used; };
struct VertexLoader {
    struct Attr { unsigned char *data; unsigned stride,type,count; } attrs[12];
    unsigned attr_count,fixed_mask;
};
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
        assert(slot && slot->vertices.empty());
        slot->vertices.resize(64);
        assert(match_mesh(l,m,indices)->vertices.size()==64);
    };
    miss();
    data[255]=8; // padding
    assert(match_mesh(l,m,indices)->vertices.size()==64);
    data[254]=9; miss();
    std::swap(indices[0],indices.back()); miss();
    native++; miss();
    vs.f[95].v[3]=1; miss();
    vs.b++; miss();
    fixed_attr[1].v[0]=1; miss();
    m.dst[0]++; miss();
    regs[1]++; miss();
    indices.pop_back();
    assert(!match_mesh(l,m,indices));
}
}
static void check_clear() {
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

static void test_textures() {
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
    test_signatures();
    test_dependencies();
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
    checks.append("}")
    test = test.replace("// GENERATED_TEV_TEST", "\n".join(checks))
    exe = Path(tmp) / "test"
    subprocess.run([sys.executable, "switch/prepare_video.py",
                    "build/upstream/clockwork-master/runtime/src", tmp], check=True)
    pica = (Path(tmp) / "pica.cpp").read_text()
    # Compare emitted triangles and residual assembler state for every
    # list alignment, including a partial triangle from the preceding draw.
    assembler = pica[pica.index("struct Assembler {"):pica.index("} assembler;")+12]
    loop = pica[pica.index("        auto vertex_at="):pica.index("        if (!shaded.empty())")]
    test += r"""
namespace assembly_test {
enum { PRIMITIVE_CONFIG };
unsigned regs[1]{};
using Vertex=unsigned;
std::vector<unsigned> stream;
void emit_triangle(unsigned a,unsigned b,unsigned c) {
    stream.insert(stream.end(),{a,b,c});
}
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
    workers = pica[pica.index("class Workers {"):pica.index("Workers *active_pool")]
    worker_test = r"""
#include <algorithm>
#include <cassert>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>
void nx_vertex_core(int) {}
""" + workers + r"""
int main() {
    for(unsigned cycle=0;cycle<16;cycle++) {
        Workers pool;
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
    raster = (Path(tmp) / "raster.cpp").read_text()
    start = raster.index("cur.color_format = (regs[COLOR_FORMAT]")
    end = raster.index("cur.depth_format =",start)
    test = test.replace("// GENERATED_TARGET_FORMAT",raster[start:end])
    subprocess.run(["g++", "-std=c++20", "-O2", "-Iswitch",
                    "-Ibuild/upstream/clockwork-master/runtime/src/video",
                    "-x", "c++", "-", "-o", str(exe)], input=test, text=True, check=True)
    subprocess.run([exe], check=True)
    print("Assembly, projection, mesh reuse, clear detection, readback dependencies, render target formats, combiner selection, texture collisions, tile cache, packed writes and display transfers passed")
