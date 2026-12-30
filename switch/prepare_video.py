"""Adapt the software renderer and track buffer flips separately from VBlank."""
from pathlib import Path
import sys

src, out = map(Path, sys.argv[1:])
pica = (src / "video/pica.cpp").read_text()
# Only generated native programs may read shared shader state in parallel.
# The interpreted path owns a mutable vertex cache and stays on one lane.
def patch(old, new):
    global pica
    assert pica.count(old) == 1, old
    pica = pica.replace(old, new)


patch("std::thread::hardware_concurrency()", "3u")
patch("std::thread([this, i] { loop(i); }).detach();",
      "threads[i-1]=std::thread([this,i] { nx_vertex_core(i); loop(i); });")
patch("    void run(size_t count,", """    std::thread threads[2];
    bool stopping=false;
    void stop() {
        {
            std::lock_guard lk(lock);
            stopping=true;
        }
        wake.notify_all();
        for(auto &t:threads) if(t.joinable()) t.join();
    }
    void run(size_t count,""")
patch("return generation != seen; });", "return stopping || generation != seen; }); if(stopping) return;")
patch("Workers &workers() {", "Workers *active_pool=nullptr;\nWorkers &workers() {")
patch("    static Workers w;", "    static Workers w; active_pool=&w;")
patch("void draw(bool indexed) {", '#include "geometry.inc"\nvoid draw(bool indexed) {')
# Keep the shaded data in its cache slot. The reference stays valid
# through assembly because no other draw can replace a slot in this loop.
patch("    if (n >= 512) {","    if (n >= 512 || (native && indexed && n >= 96)) {")
patch("static std::vector<Vertex> shaded;", "static std::vector<Vertex> scratch;")
patch("        shaded.resize(unique.size());", """        auto *mesh=native ? match_mesh(loader,map,unique) : nullptr;
        auto &shaded=mesh ? mesh->vertices : scratch;
        bool hit=mesh && !shaded.empty();
        if(!hit) shaded.resize(unique.size());""")
patch("workers().run(unique.size(), [&](size_t begin, size_t end) {",
      "auto shade_range=[&](size_t begin, size_t end) {")
patch("        });\n        for (uint32_t i = 0; i < n; i++) assembler.push", """        };
        if(hit) {
            reused_vertices.fetch_add(unique.size(),std::memory_order_relaxed);
        } else {
            if(native) native_vertices.fetch_add(unique.size(),std::memory_order_relaxed);
            if(native && unique.size()>=256) workers().run(unique.size(),shade_range);
            else shade_range(0,unique.size());
        }
        for (uint32_t i = 0; i < n; i++) assembler.push""")
# Use references for complete triangle lists. Preserve partial primitives
# at either end for subsequent draws and keep strip/fan winding unchanged.
patch("        for (uint32_t i = 0; i < n; i++) assembler.push(shaded[size_t(slot[index_at(i)])]);",
      """        auto vertex_at=[&](uint32_t i)->const Vertex& { return shaded[size_t(slot[index_at(i)])]; };
        uint32_t i=0, topology=(regs[PRIMITIVE_CONFIG]>>8)&3;
        if(topology==0 || topology==3) {
            while(i<n && assembler.list_count) assembler.push(vertex_at(i++));
            for(;n-i>=3;i+=3) emit_triangle(vertex_at(i),vertex_at(i+1),vertex_at(i+2));
        }
        for(;i<n;i++) assembler.push(vertex_at(i));""")
# Prepare a compact scatter list once per draw.
patch("    int8_t semantic[16][4];", """    int8_t semantic[16][4];
    uint8_t src[28],dst[28],used=0;""")
patch("semantic[reg][c] = sem < SEMANTIC_COUNT ? int8_t(sem) : -1;",
      """if(sem<SEMANTIC_COUNT) {
                    src[used]=reg*4+c;
                    dst[used++]=sem;
                }""")
a = pica.index("    for (int r = 0; r < 16; r++)",pica.index("Vertex shade("))
b = pica.index("    // colors are clamped",a)
pica = pica[:a]+"""    for(unsigned k=0;k<map.used;k++) {
        unsigned i=map.src[k];
        v.a[map.dst[k]]=out[i/4][i%4];
    }
"""+pica[b:]
pica = 'extern "C" void nx_vertex_core(int);\n' + pica + """
extern "C" void nx_stop_vertices() {
    if(pica::active_pool) pica::active_pool->stop();
}
"""
pica = pica.replace("ShaderSetup vs;", """ShaderSetup vs;
using Native = void (*)(const ShaderSetup&, const Vec4*, Vec4*);
Native find_native(const ShaderSetup &, uint32_t);
std::atomic<unsigned> native_vertices{}, other_vertices{}, reused_vertices{};""")
pica = pica.replace("Vertex shade(", '#include "vertex_cache.inc"\nVertex shade(')
pica = pica.replace("run_shader(vs, regs[VS_ENTRY]", "shade_cached(regs[VS_ENTRY]")
pica = pica.replace("begin_draw();", "begin_draw(); select_program();")
# Batch stats on the submitting core to avoid contention between shader lanes.
patch("        // indexed draws reuse shaded vertices", "        unsigned runs=0;")
patch("                    e.v = shade(attrs, map);","                    ++runs; e.v = shade(attrs, map);")
patch("                Vertex v = shade(attrs, map);","                ++runs; Vertex v = shade(attrs, map);")
patch("    }\n    time_vertices +=", """        if(native) native_vertices.fetch_add(runs,std::memory_order_relaxed);
    }
    time_vertices +=""")
patch("        assembler.push(shade(immediate, OutputMap()));", """        if(native) native_vertices.fetch_add(1,std::memory_order_relaxed);
        assembler.push(shade(immediate, OutputMap()));""")
assert pica.count("flush_draws();") == 1
pica = pica.replace("flush_draws();", "flush_draws(); ::finish_draw();")
(out / "pica.cpp").write_text("#include <arm_acle.h>\nvoid finish_draw();\n" + pica)
raster = (src / "video/raster.cpp").read_text()
# PICA render-target IDs 2/3 are reversed relative to the GX transfer and
# LCD IDs. Normalize once here for both hardware and fallback draws.
target = "cur.color_format = (regs[COLOR_FORMAT] >> 16) & 7;"
assert raster.count(target) == 1
raster = raster.replace(target, target + """
    if (cur.color_format == 2) cur.color_format = FB_RGB5A1;
    else if (cur.color_format == 3) cur.color_format = FB_RGB565;""")
# Disabled texture registers can retain the previous render target.
# Only a real sampling dependency should split the current render pass.
a = raster.index("        // render-to-texture:")
b = raster.index("        wide_before_texture(tex);",a)
raster = raster[:a] + """        uint32_t tex = (regs[base] & 0x0FFFFFFF) << 3;
""" + raster[b:]
marker = "    latch_tev();"
assert raster.count(marker)==1
raster = raster.replace(marker,marker+"""
    for(unsigned u=0;u<3;u++) if(cur.sample_tex[u]) {
        auto &tex=cur.tex[u];
        auto reads=[&](uint8_t *base,size_t len) {
            return base && uintptr_t(tex.data)<uintptr_t(base)+len &&
                   uintptr_t(base)<uintptr_t(tex.data)+tex.bytes;
        };
        for(auto &d:batch) {
            const auto &s=d.st;
            size_t pixels=size_t(s.width)*s.height;
            if(reads(s.color,pixels*s.color_bpp) || reads(s.depth,pixels*s.depth_bpp)) {
                flush_draws();
                break;
            }
        }
    }""")
prefix = """
#include <array>
#include <bit>
#include <map>
#include <vector>
#include <cstdint>
#include <cstring>
bool dispatch_tiles(std::vector<uint32_t>&,const std::vector<uint32_t>&,uint8_t*,size_t,uint8_t*,size_t,unsigned);
void count_cpu(unsigned);
void count_projected(unsigned);
void count_lighting(unsigned,unsigned);
void finish_draw();
void count_merge(unsigned);
void sync_source(const void*,size_t);
"""
start = raster.index("// ---- worker pool ----")
end = raster.index("// ---- clipping", start)
raster = raster[:start] + '#include "tiles.inc"\n' + raster[end:]
start = raster.index("    if (batch_pixels < 8192)")
end = raster.index("    batch.clear();", start)
raster = raster[:start] + '    render_tiles();\n' + raster[end:]
marker = "    // clipping is only needed when a vertex is outside"
assert raster.count(marker) == 1
start = raster.index(marker)
end = raster.index("    for (int plane = 0; plane < 7 && n",start)
raster = raster[:start] + """    if(cur.wide) {
        unsigned ca=outside(in[0],ky),cb=outside(in[1],ky),cc=outside(in[2],ky);
        if(ca&cb&cc) return;
        inside=!(ca|cb|cc);
    }
""" + raster[end:]
# The normal viewport needs no polygon storage until clipping is required.
marker = "    Vertex buf_a[16], buf_b[16];"
assert raster.count(marker)==1
raster = raster.replace(marker, """    auto outside=[](const Vertex &v,float ky) {
        unsigned mask=0;
        for(int p=0;p<7;p++) mask |= unsigned(!(plane_distance(v,p,ky)>=0))<<p;
        return mask;
    };
    bool inside=false;
    if(!cur.wide) {
        unsigned ca=outside(v0,1.f),cb=outside(v1,1.f),cc=outside(v2,1.f);
        if(ca&cb&cc) return;
        inside=!(ca|cb|cc);
        if(inside && cur.color && cur.width<=1024 && cur.height<=1024 && eligible(cur)) {
            queue_projection(v0,v1,v2);
            return;
        }
    }
""" + marker)
(out / "raster.cpp").write_text(prefix + raster)

transfer = (src / "video/transfer.cpp").read_text()
marker = "    auto src_offset ="
assert transfer.count(marker) == 1
transfer = transfer.replace("void convert_transfer(", '#include "transfer.inc"\nvoid convert_transfer(')
transfer = transfer.replace(marker, """
    if (!input_linear && !tiled_both && !scale && in_w>=w && in_h>=h &&
        !((in_w|w|h)&7) && in_fmt==out_fmt && ibpp==2 &&
        (uintptr_t(src)+size_t(in_w)*in_h*2<=uintptr_t(dst) ||
         uintptr_t(dst)+size_t(w)*h*2<=uintptr_t(src)))
        return untile16(src,dst,in_w,w,h,flip);
    if (!input_linear && !tiled_both && !scale && in_w==w && in_h==h &&
        !(w%8) && !(h%8) && in_fmt<=4 && out_fmt==FB_RGB8 &&
        (uintptr_t(src)+size_t(w)*h*ibpp<=uintptr_t(dst) ||
         uintptr_t(dst)+size_t(w)*h*obpp<=uintptr_t(src))) {
        static constexpr auto table = std::array{to_rgb<0>,to_rgb<1>,to_rgb<2>,to_rgb<3>,to_rgb<4>};
        return table[in_fmt](src,dst,w,h,flip);
    }
""" + marker)
(out / "transfer.cpp").write_text("#include <array>\n#include <vector>\n" + transfer + """
namespace pica {
// Compare the raw LCD rows first. The game can update a buffer in place,
// so checking just the address would miss some screen changes.
bool lcd_changed(int screen,uint32_t addr,uint32_t stride,uint32_t format,int width) {
    struct Last { uint32_t stride,format; std::vector<uint8_t> bytes; };
    static Last cache[2];
    auto &prev=cache[screen];
    uint32_t pitch=std::max(stride,240*fb_bpp((format&7)>4 ? FB_RGB8 : format&7));
    if(pitch>4096) { prev.bytes.clear(); return true; }
    size_t size=size_t(width)*pitch;
    auto ptr=any_ptr(addr,size);
    if(!ptr) { prev.bytes.clear(); return true; }
    if(prev.stride==stride && prev.format==format && prev.bytes.size()==size &&
       !memcmp(prev.bytes.data(),ptr,size)) return false;
    prev.stride=stride;
    prev.format=format;
    prev.bytes.assign(ptr,ptr+size);
    return true;
}
}
""")

gsp = (src / "hle/gsp.cpp").read_text()
gsp = gsp.replace("namespace hle {", """namespace pica {
bool lcd_changed(int,uint32_t,uint32_t,uint32_t,int);
}
namespace hle {""",1)
gsp = gsp.replace("if (!lcd[screen].addr) continue;", """if (!lcd[screen].addr) continue;
            if (!pica::lcd_changed(screen,lcd[screen].addr,lcd[screen].stride,
                                   lcd[screen].format,widths[screen])) continue;""")
at = "lcd[screen] = {info[1], info[3], info[4]};"
if gsp.count(at) != 1:
    raise ValueError("Unexpected GSP implementation")
(out / "gsp.cpp").write_text('extern "C" void nx_flip();\n' + gsp.replace(at,
    "if (!screen && info[1] && info[1] != lcd[screen].addr) nx_flip();\n        " + at))
