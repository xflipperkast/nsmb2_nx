"""Host regression checks for the exact tile cache and display conversion."""
from pathlib import Path
import subprocess
import tempfile

src = Path("switch/deko.cpp").read_text()
cache = src[src.index("struct CachedBatch"):src.index('\n}\n\nextern "C" bool deko_start')]
test = r"""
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
""" + cache + r"""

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

int main() {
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
    using namespace pica;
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
    exe = Path(tmp) / "test"
    subprocess.run(["g++", "-std=c++20", "-O2", "-Iswitch",
                    "-Ibuild/upstream/clockwork-master/runtime/src/video",
                    "-x", "c++", "-", "-o", str(exe)], input=test, text=True, check=True)
    subprocess.run([exe], check=True)
    print("Tile relocation, invalidation and RGB conversion passed")
