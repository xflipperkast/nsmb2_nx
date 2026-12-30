"""Adapt the software renderer and track buffer flips separately from VBlank."""
from pathlib import Path
import sys

src, out = map(Path, sys.argv[1:])
pica = (src / "video/pica.cpp").read_text()
# Keep a single owner of the cache and avoid detached threads surviving NRO unload.
pica = pica.replace("std::thread::hardware_concurrency()", "1u")
pica = pica.replace("ShaderSetup vs;", """ShaderSetup vs;
using Native = void (*)(const ShaderSetup&, const Vec4*, Vec4*);
Native find_native(const ShaderSetup &, uint32_t);
std::atomic<unsigned> native_vertices{}, other_vertices{};""")
pica = pica.replace("Vertex shade(", '#include "vertex_cache.inc"\nVertex shade(')
pica = pica.replace("run_shader(vs, regs[VS_ENTRY]", "shade_cached(regs[VS_ENTRY]")
pica = pica.replace("begin_draw();", "begin_draw(); select_program();")
(out / "pica.cpp").write_text("#include <arm_acle.h>\n" + pica)
raster = (src / "video/raster.cpp").read_text()
prefix = """
#include <array>
#include <bit>
#include <map>
#include <vector>
#include <cstdint>
#include <cstring>
bool dispatch_tiles(const std::vector<uint32_t>&,const std::vector<uint32_t>&,uint8_t*,size_t,uint8_t*,size_t,unsigned);
void count_cpu(unsigned);
"""
start = raster.index("// ---- worker pool ----")
end = raster.index("// ---- clipping", start)
raster = raster[:start] + '#include "tiles.inc"\n' + raster[end:]
start = raster.index("    if (batch_pixels < 8192)")
end = raster.index("    batch.clear();", start)
raster = raster[:start] + '    render_tiles();\n' + raster[end:]
marker = "    // clipping is only needed when a vertex is outside"
assert raster.count(marker) == 1
raster = raster.replace(marker, """    // Reject whole offscreen primitives before polygon clipping.
    for (int plane=0;plane<7;++plane)
        if (plane_distance(in[0],plane,ky)<0 && plane_distance(in[1],plane,ky)<0 &&
            plane_distance(in[2],plane,ky)<0) return;
""" + marker)
(out / "raster.cpp").write_text(prefix + raster)

transfer = (src / "video/transfer.cpp").read_text()
marker = "    auto src_offset ="
assert transfer.count(marker) == 1
transfer = transfer.replace("void convert_transfer(", '#include "transfer.inc"\nvoid convert_transfer(')
transfer = transfer.replace(marker, """    if (!input_linear && !tiled_both && !scale && in_w==w && in_h==h &&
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
