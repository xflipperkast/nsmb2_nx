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


patch("lanes == 1 || count < 64", "lanes == 1 || count < 3")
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
# A render thread that finishes its own slice can also take a slice
# whose worker hasn't been scheduled yet. Ownership and the outstanding
# count are protected by the same lock as the job lifetime.
patch("int lanes = 1, pending = 0;", "int lanes = 1, pending = 0, unclaimed = 0;")
patch("pending = lanes - 1, generation++;", "pending = unclaimed = lanes - 1, generation++;")
patch("seen = generation, fn = job, count = job_count;", """seen = generation;
                if(!unclaimed) continue;
                lane = unclaimed--;
                fn = job;
                count = job_count;""")
patch("        done.wait(lk, [&] { return pending == 0; });", """        while(unclaimed) {
            int lane=unclaimed--;
            lk.unlock();
            slice(lane, fn, count);
            lk.lock();
            --pending;
        }
        done.wait(lk, [&] { return pending == 0; });""")
patch("Workers &workers() {", "Workers *active_pool=nullptr;\nWorkers &workers() {")
patch("    static Workers w;", "    static Workers w; active_pool=&w;")
patch("namespace pica {", """namespace pica {
bool start_mesh(unsigned);
extern thread_local bool wideCandidate;
void mesh_triangle(const Vertex&,const Vertex&,const Vertex&,unsigned);
""")
patch("void draw(bool indexed) {", '#include "geometry.inc"\n#include "submit_model.inc"\nvoid draw(bool indexed) {')
# Keep the shaded data in its cache slot. The reference stays valid
# through assembly because no other draw can replace a slot in this loop.
patch("    if (n >= 512) {","    if (n >= 512 || (native && indexed && n >= 48)) {")
patch("    if (n >= 512 || (native && indexed && n >= 48)) {", """    if(native && indexed && n>=18 && n<=262144 &&
       (wide ? submit_model<true>(loader,map,{},{},n,[&](unsigned i){ return load16(indices+2*i); })
             : submit_model<true>(loader,map,{},{},n,[&](unsigned i){ return indices[i]; }))) {
        dense_indices+=n;
    } else if (n >= 512 || (native && indexed && n >= 48)) {""")
# The Switch always uses a fixed two-screen layout. Desktop scene
# classification hashes bottom-screen textures and consumes the last W.
patch("    count_draw(n && std::fabs(w - 1.0f) > 1e-4f);", "")
patch("static std::vector<Vertex> shaded;", "static std::vector<Vertex> scratch;")
patch("        shaded.resize(unique.size());", """        if(!submit_model(loader,map,unique,slot,n,index_at)) {
        auto lookup_start=std::chrono::steady_clock::now();
        auto *mesh=native ? match_mesh(loader,map,unique) : nullptr;
        auto shade_start=std::chrono::steady_clock::now();
        lookup_ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(shade_start-lookup_start).count(),std::memory_order_relaxed);
        auto &shaded=mesh ? *mesh->vertices : scratch;
        bool hit=mesh && !shaded.empty();
        static std::vector<uint8_t> scratch_clip;
        auto &clip=mesh ? mesh->clip : scratch_clip;
        if(!hit) {
            shaded.resize(unique.size());
            clip.resize(unique.size());
        }""")
patch("            Vec4 attrs[16];\n            for (size_t k", """            Vec4 attrs[16]{};
            size_t lane=begin/((unique.size()+2)/3);
            for (size_t k""")
patch("shaded[k] = shade(attrs, map);","""shaded[k] = shade(attrs, map,reads[lane]);
                const float *p=shaded[k].a+POS;
                clip[k]=unsigned(!(p[3]-p[0]>=0)) | (unsigned(!(p[3]+p[0]>=0))<<1) |
                    (unsigned(!(p[3]-p[1]>=0))<<2) | (unsigned(!(p[3]+p[1]>=0))<<3) |
                    (unsigned(!(-p[2]>=0))<<4) | (unsigned(!(p[3]+p[2]>=0))<<5) |
                    (unsigned(!(p[3]-1.e-5f>=0))<<6);""")
patch("workers().run(unique.size(), [&](size_t begin, size_t end) {",
      "alignas(64) uint8_t reads[3][128]{}; auto shade_range=[&](size_t begin, size_t end) {")
patch("        });\n        for (uint32_t i = 0; i < n; i++) assembler.push", """        };
        if(hit) {
            reused_vertices.fetch_add(unique.size(),std::memory_order_relaxed);
        } else {
            if(mesh) mesh_misses.fetch_add(unique.size(),std::memory_order_relaxed);
            if(native) native_vertices.fetch_add(unique.size(),std::memory_order_relaxed);
            auto original=native;
            if(native && unique.size()>=48) native=prepare_skin(native,vs,reads[0]);
            if(native!=original) skin_vertices.fetch_add(unique.size(),std::memory_order_relaxed);
            if(native && unique.size()>=256) workers().run(unique.size(),shade_range);
            else if(!unique.empty()) shade_range(0,unique.size());
            native=original;
            if(mesh) mesh->record(reads);
            shade_ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-shade_start).count(),std::memory_order_relaxed);
        }
        for (uint32_t i = 0; i < n; i++) assembler.push""")
# Use references for complete triangle lists. Preserve partial primitives
# at either end for subsequent draws and keep strip/fan winding unchanged.
patch("        for (uint32_t i = 0; i < n; i++) assembler.push(shaded[size_t(slot[index_at(i)])]);",
      """        if(!submit_shaded(mesh,shaded,clip,slot,n,index_at)) {
        auto vertex_at=[&](uint32_t i)->const Vertex& { return shaded[size_t(slot[index_at(i)])]; };
        uint32_t i=0, topology=(regs[PRIMITIVE_CONFIG]>>8)&3;
        bool fast=!deferring && draw_log_state!=2 && start_mesh(topology==1 || topology==2 ? n : n/3);
        auto triangle=[&](unsigned a,unsigned b,unsigned c) {
            if(!fast) return emit_triangle(shaded[a],shaded[b],shaded[c]);
            unsigned x=clip[a],y=clip[b],z=clip[c];
            if(!(x&y&z&(wideCandidate?~12u:~0u))) mesh_triangle(shaded[a],shaded[b],shaded[c],x|y|z);
        };
        if(topology==0 || topology==3) {
            while(i<n && assembler.list_count) assembler.push(vertex_at(i++));
            for(;n-i>=3;i+=3)
                triangle(slot[index_at(i)],slot[index_at(i+1)],slot[index_at(i+2)]);
        } else if(n>=3 && !assembler.ready && assembler.next==0) {
            unsigned prev[2]={unsigned(slot[index_at(0)]),unsigned(slot[index_at(1)])};
            unsigned next=topology==1 ? 0 : 1;
            for(i=2;i<n;i++) {
                unsigned k=slot[index_at(i)];
                triangle(prev[0],prev[1],k);
                prev[next]=k;
                if(topology==1) next^=1;
            }
            assembler.buffer[0]=shaded[prev[0]];
            assembler.buffer[1]=shaded[prev[1]];
            assembler.next=next;
            assembler.ready=true;
        }
        for(;i<n;i++) assembler.push(vertex_at(i));
        }""")
patch("        for (uint32_t index : unique) slot[index] = -1;", "        }\n        for (uint32_t index : unique) slot[index] = -1;")
# Prepare a compact scatter list once per draw.
patch("struct OutputMap {", 'struct OutputMap {\n    ModelOutput model;')
patch("            reg++;\n        }\n    }\n};","            reg++;\n        }\n        model.prepare(src,dst,used);\n    }\n};")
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
void pack_parallel(size_t n,const std::function<void(size_t,size_t)> &fn) {
    pica::workers().run(n,fn);
}
extern "C" void nx_stop_vertices() {
    if(pica::active_pool) pica::active_pool->stop();
}
"""
pica = pica.replace("ShaderSetup vs;", """ShaderSetup vs;
using Native = void (*)(const ShaderSetup&, const Vec4*, Vec4*, uint8_t*);
Native find_native(const ShaderSetup &, uint32_t);
Native prepare_skin(Native,const ShaderSetup &,uint8_t *);
std::atomic<unsigned> dense_indices{},skin_vertices{},model_candidates{},model_vertices{};
std::atomic<unsigned> native_vertices{}, other_vertices{}, reused_vertices{}, mesh_misses{}, small_vertices{};
std::atomic<int64_t> lookup_ns{}, shade_ns{};""")
pica = pica.replace("Vertex shade(", '#include "vertex_cache.inc"\nVertex shade(')
patch("Vertex shade(const Vec4 attrs[16], const OutputMap &map) {",
      "Vertex shade(const Vec4 attrs[16], const OutputMap &map,uint8_t *reads=nullptr) {")
patch('#include "vertex_cache.inc"', """#include "vertex_cache.inc"
#include "vertex_feed.inc"
Vertex shade_mapped(const Vec4 *in,const OutputMap &map,uint8_t *reads);""")
patch("Vec4 in[16] = {}, out[16] = {};", "Vec4 in[16] = {};")
patch("    run_shader(vs, regs[VS_ENTRY] & 0xFFFF, in, out);", """    return shade_mapped(in,map,reads);
}
Vertex shade_mapped(const Vec4 *in,const OutputMap &map,uint8_t *reads) {
    Vec4 out[16]{};
    run_shader(vs, regs[VS_ENTRY] & 0xFFFF, in, out);""")
patch("            Vec4 attrs[16]{};", """            VertexFeed feed(loader,(regs[VS_INPUT_CONFIG]&15)+1,
                regs[VS_INPUT_MAP_LO] | (uint64_t(regs[VS_INPUT_MAP_HI])<<32));""")
patch("loader.read(unique[k], attrs);","feed.read(unique[k]);")
patch("shaded[k] = shade(attrs, map,reads[lane]);", """if(native && map.model.direct) {
                    Vec4 out[16]{};
                    native(vs,feed.in,out,reads[lane]);
                    map.model.write(shaded[k],out);
                } else shaded[k]=shade_mapped(feed.in,map,reads[lane]);""")
patch("run_shader(vs, regs[VS_ENTRY] & 0xFFFF, in, out);",
      "uint8_t scratch[96]; shade_cached(regs[VS_ENTRY] & 0xFFFF,in,out,reads ? reads : scratch);")
pica = pica.replace("begin_draw();", "begin_draw(); select_program();")
# Batch stats on the submitting core to avoid contention between shader lanes.
# Small animated objects use the same mapped input feed as large meshes.
# Four local validity words replace 256 scattered tag clears per draw.
a=pica.index("        // indexed draws reuse shaded vertices")
b=pica.index("    }\n    time_vertices +=",a)
pica=pica[:a]+"""        unsigned runs=0;
        VertexFeed feed(loader,(regs[VS_INPUT_CONFIG]&15)+1,
            regs[VS_INPUT_MAP_LO] | (uint64_t(regs[VS_INPUT_MAP_HI])<<32));
        uint8_t reads[96]{};
        auto small_vertex=[&](uint32_t index) {
            ++runs;
            feed.read(index);
            if(native && map.model.direct) {
                Vec4 out[16]{};
                native(vs,feed.in,out,reads);
                Vertex v{};
                map.model.write(v,out);
                return v;
            }
            return shade_mapped(feed.in,map,reads);
        };
        struct Entry { uint32_t index; Vertex v; };
        static Entry cache[256];
        uint64_t valid[4]{};
        for(uint32_t i=0;i<n;++i) {
            uint32_t index=index_at(i);
            if(indexed) {
                unsigned k=index&255;
                auto &e=cache[k];
                uint64_t mask=uint64_t(1)<<(k&63);
                if(!(valid[k>>6]&mask) || e.index!=index) {
                    e.v=small_vertex(index);
                    e.index=index;
                    valid[k>>6]|=mask;
                }
                assembler.push(e.v);
                w=e.v.a[POS+3];
            } else {
                Vertex v=small_vertex(index);
                assembler.push(v);
                w=v.a[POS+3];
            }
        }
""" + pica[b:]
patch("    }\n    time_vertices +=", """        if(native) {
            small_vertices.fetch_add(runs,std::memory_order_relaxed);
            native_vertices.fetch_add(runs,std::memory_order_relaxed);
        }
    }
    time_vertices +=""")
patch("        assembler.push(shade(immediate, OutputMap()));", """        if(native) native_vertices.fetch_add(1,std::memory_order_relaxed);
        assembler.push(shade(immediate, OutputMap()));""")
# Keep processing every register write and jump for the second eye.
# Limit suppression to the main 256x416 color buffer, including immediate
# vertices. The assembler cannot carry partial primitives across eyes.
patch("void draw(bool indexed) {", """bool omit_eye_draw() {
    return mono_eye && ((regs[COLOR_ADDR]&0xfffffff)<<3)==0x180b8000 &&
        (regs[FB_DIM]&0x7ff)==256 && ((regs[FB_DIM]>>12)&1023)==415;
}
void draw(bool indexed) {
    if(omit_eye_draw()) { assembler.reset(); return; }""")
patch("        immediate_count = 0;\n        begin_draw();", "        immediate_count = 0;\n        if(omit_eye_draw()) { assembler.reset(); return; }\n        begin_draw();")
pica='namespace pica { thread_local bool mono_eye=false; thread_local unsigned splitPass=0; }\n'+pica
patch("void process_command_list(uint32_t addr, uint32_t size) {",
      '#include "command_burst.inc"\nvoid process_command_list(uint32_t addr, uint32_t size) {')
patch("            jump = write(id, value, mask);", """            jump = write(id, value, mask);
            if(extra>=4 && !consecutive && mask==~0u && extra<=unsigned(end-p) &&
               write_burst(id,p,extra)) {
                p+=extra+(extra&1);
                continue;
            }""")
assert pica.count("flush_draws();") == 1
pica = pica.replace("flush_draws();", "flush_draws(); ::finish_draw(); splitPass=0;")
pica = '#include "indexed_model.h"\n' + pica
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
    // A different color surface already mandates a separate graphics
    // packet. Start it now while the next surface's vertices are shaded.
    if(!batch.empty() && batch.back().st.color!=cur.color) flush_draws();
    // Bound the target addresses once as the batch grows. Most textures
    // are outside this interval and need no walk over earlier draw states.
    static uintptr_t low=UINTPTR_MAX,high=0;
    auto extend=[&](uint8_t *base,size_t len) {
        if(!base) return;
        low=std::min(low,uintptr_t(base));
        high=std::max(high,uintptr_t(base)+len);
    };
    for(unsigned u=0;u<3;u++) if(cur.sample_tex[u]) {
        auto &tex=cur.tex[u];
        if(batch.empty() || uintptr_t(tex.data)>=high || uintptr_t(tex.data)+tex.bytes<=low) continue;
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
    }
    if(batch.empty()) { low=UINTPTR_MAX; high=0; }
    extend(cur.color,size_t(cur.width)*cur.height*cur.color_bpp);
    extend(cur.depth,size_t(cur.width)*cur.height*cur.depth_bpp);""")
prefix = """
#include <array>
#include <bit>
#include <functional>
#include "indexed_model.h"
#include <atomic>
namespace pica { extern std::atomic<unsigned> model_vertices; thread_local bool wideCandidate=false; }
void pack_parallel(size_t,const std::function<void(size_t,size_t)>&);
#include <map>
#include <vector>
#include <cstdint>
#include <cstring>
#include "texture_sources.h"
bool dispatch_tiles(std::vector<uint32_t>&,const std::vector<uint32_t>&,const TextureSources&,uint8_t*,size_t,uint8_t*,size_t,unsigned);
namespace pica { struct LightingState; unsigned pack_lights(const LightingState&,std::vector<uint32_t>&); }
void count_cpu(unsigned);
void count_indexed(unsigned);
void count_projected(unsigned);
bool earlyTerrain();
void count_lighting(unsigned,unsigned);
void finish_draw();
void count_merge(unsigned);
void sync_source(const void*,size_t);
"""
raster = raster.replace("    std::vector<Triangle> tris;", "    std::vector<Triangle> tris;\n    std::unique_ptr<IndexedModel> model;")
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
        float side=wideCandidate && cur.depth_test && cur.depth_func!=1 && cur.width==256 && cur.height==416 ? 16.f/15.f : 1.f;
        unsigned ca=outside(v0,side),cb=outside(v1,side),cc=outside(v2,side);
        if(ca&cb&cc) return;
        inside=!(ca|cb|cc);
        if(inside && cur.color && cur.width<=1024 && cur.height<=1024 && eligible(cur)) {
            queue_projection(v0,v1,v2);
            return;
        }
    }
""" + marker)
raster=raster.replace("    float ky = 1.0f;", """    float ky = wideCandidate && cur.depth_test && cur.depth_func!=1 && cur.width==256 && cur.height==416 ? 16.f/15.f : 1.f;""")
raster += """
namespace pica {
bool start_mesh(unsigned count) {
    if(gpu::active() || cur.skip || cur.wide || !cur.color ||
       cur.width>1024 || cur.height>1024 || !eligible(cur)) return false;
    triangles.reserve(std::min(count,8192u));
    return true;
}
thread_local bool intermediateLCD=false;
bool queue_model(IndexedModel &&model) {
    if(!triangles.empty() || !(cur.half_w>0 && cur.half_w<=1024 &&
                               cur.half_h>0 && cur.half_h<=1024)) return false;
    // Start the large lit terrain batch while later draws are still
    // being decoded. Keep the final fence at the usual list boundary.
    // At 4x a crowded scene can also submit a large group of models
    // while the CPU prepares the tail. Bound the total to two splits.
    extern thread_local unsigned splitPass;
    bool crowd=splitPass==1 && batch.size()>=32 && earlyTerrain();
    if((!splitPass || crowd) && cur.width==256 && cur.height==416 && cur.lighting && batch.size()>=3 &&
       batch.front().st.color==cur.color && batch.front().st.color_format==cur.color_format) {
        unsigned indices=0;
        for(auto &draw:batch) if(draw.model) indices+=draw.model->indices.size();
        if(crowd ? indices>=30000 : ((batch.size()>=10 && indices>=6000) || (indices>=300 && earlyTerrain()))) {
            // The accepted model below must render to this same LCD.
            // Keep the attachments on the GPU until a read or the final pass.
            ++splitPass; intermediateLCD=true;
            flush_draws();
            intermediateLCD=false;
        }
    }
    batch.push_back({cur,{},std::make_unique<IndexedModel>(std::move(model))});
    return true;
}
void mesh_triangle(const Vertex &a,const Vertex &b,const Vertex &c,unsigned outside) {
    if(outside) draw_triangle(a,b,c);
    else queue_projection(a,b,c);
}
}
"""
(out / "raster.cpp").write_text(prefix + raster)

transfer = (src / "video/transfer.cpp").read_text()
lcd_marker = "    // the LCDs scan out rotated:"
assert transfer.count(lcd_marker)==1
transfer=transfer.replace(lcd_marker,"""    if(format==FB_RGB565 && !(width%8) && !(height%8)) {
        // Rotate a block of columns together. Sequential destination
        // writes keep the timer thread out of the guest lock sooner.
        for(int x=0;x<width;x+=8) for(int y=0;y<height;y+=8) {
            uint32_t tile[8][8];
            for(int i=0;i<8;i++) {
                auto p=fb+size_t(x+i)*stride+(height-y-8)*2;
                for(int j=0;j<8;j++) {
                    auto c=fb_decode(FB_RGB565,p+2*j);
                    tile[7-j][i]=0xff000000u|(c.b<<16)|(c.g<<8)|c.r;
                }
            }
            for(int j=0;j<8;j++)
                memcpy(out+4*((y+j)*width+x),tile[j],32);
        }
        return;
    }
""" + lcd_marker)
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
# Pace guest display interrupts at the Switch display rate. The original
# 16.715 ms cadence slips one refresh about every 5.8 seconds at 60 Hz.
assert gsp.count("16715000;       // ~59.83 Hz")==1
gsp=gsp.replace("16715000;       // ~59.83 Hz","16666667;       // Switch 60 Hz")
gsp = gsp.replace("    std::mutex gx_lock;", "    std::mutex gx_lock;\n    MonoDisplay mono; TopScanout scanout;")
# Peek only inside the submitted ring range. Copy the following command
# under the kernel lock before run_command can yield to another thread.
assert gsp.count("            run_command(c, lk);")==1
gsp=gsp.replace("void run_command(const uint32_t *c,", "void run_command(const uint32_t *c, const uint32_t *following,")
gsp=gsp.replace("            run_command(c, lk);", """            uint32_t next[8];
            bool peek=(c[0]&255)==1 && i+1<count;
            if(peek) std::memcpy(next,q+0x20+((index+i+1)%15)*0x20,sizeof next);
            run_command(c,peek ? next : nullptr,lk);""")
gsp = gsp.replace("        switch (c[0] & 0xFF) {", """        if(mono.predicted)
            count_prediction(MonoDisplay::isTopTransfer(c) && c[2]==MonoDisplay::partner(mono.left));
        auto mirror=mono.command(c,following);
        switch (c[0] & 0xFF) {""")
gsp = gsp.replace("            if (command_lists++", """            pica::mono_eye=mono.right;
            // EU top eye command lists are 0x190 bytes. Both LCDs
            // reuse the same padded color target in guest VRAM.
            topList=(c[2]==0x190 && !c[3]) ||
                    (MonoDisplay::isTopTransfer(following) && MonoDisplay::partner(following[2]));
            pica::wideCandidate=topList && settings_wide()!=0;
            if (command_lists++""")
gsp = gsp.replace("            raise(P3D);", """            pica::mono_eye=false;
            raise(P3D);""")
gsp = gsp.replace("            pica::display_transfer(c[1]", """            if(mirror) {
                std::memcpy(mem::ptr(c[2]),mem::ptr(mirror),MonoDisplay::bytes);
                count_mono();
            } else pica::display_transfer(c[1]""")
gsp = gsp.replace("namespace hle {", """#include "mono.h"
extern "C" unsigned settings_wide();
void count_mono();
void count_prediction(bool);
extern thread_local bool topList;
void hdTransfer(const uint8_t *,unsigned,bool);
bool hdPresent(unsigned,unsigned,unsigned);
namespace pica {
extern thread_local bool mono_eye,wideCandidate;
bool lcd_changed(int,uint32_t,uint32_t,uint32_t,int);
}
namespace hle {""",1)
gsp = gsp.replace("            raise(PPF);\n            break;\n        case 0x04:", """            hdTransfer(mem::ptr(c[1]),c[2],c[1]==MonoDisplay::target &&
                       c[3]==0x1a00100 && c[4]==c[3] && c[5]==0x2200);
            scanout.completed(c);
            raise(PPF);
            break;
        case 0x04:""")
gsp = gsp.replace("pica::read_lcd(lcd[screen].addr,", "pica::read_lcd(source,")
gsp = gsp.replace("if (!lcd[screen].addr) continue;", """if (!lcd[screen].addr) continue;
            auto source=screen ? lcd[screen].addr : scanout.next(lcd[0].addr,lcd[0].stride,lcd[0].format);
            if (!source || !pica::lcd_changed(screen,source,lcd[screen].stride,
                                   lcd[screen].format,widths[screen])) continue;
            if(!screen && hdPresent(source,lcd[0].stride,lcd[0].format)) continue;""")
# In 4x mode, consume the guest ring at submission time. The graphics
# worker alone executes commands. Interrupts stay under the kernel lock.
gsp = """#include "lifetime.h"
#include <thread>
#include <condition_variable>
bool asyncGraphics();
extern "C" void nx_vertex_core(int);
namespace {
std::thread gxWorker;
std::condition_variable gxWake;
}
void stopGraphicsWorker() {
    gxWake.notify_all();
    if(gxWorker.joinable()) gxWorker.join();
}
""" + gsp
gsp=gsp.replace("    void process_queue(", """    struct Job {
        uint32_t words[8],next[8];
        bool peek;
    };
    std::array<Job,64> jobs{};
    unsigned head=0,queued=0;
    bool workerFailed=false;
    void graphicsLoop() {
        nx_vertex_core(1);
        try {
            std::unique_lock lk(kernel::k().lock);
            while(!nx_stopping) {
                gxWake.wait(lk,[&]{return queued || nx_stopping;});
                if(nx_stopping) break;
                auto job=jobs[head];
                head=(head+1)%jobs.size();
                --queued;
                gxWake.notify_all();
                run_command(job.words,job.peek?job.next:nullptr,lk);
            }
        } catch(const GuestStop &) {
            std::lock_guard lk(kernel::k().lock);
            workerFailed=true;
            gxWake.notify_all();
        }
    }

    void process_queue(""")
gsp=gsp.replace("            run_command(c,peek ? next : nullptr,lk);", """            if(asyncGraphics()) {
                if(!gxWorker.joinable()) gxWorker=std::thread([this]{graphicsLoop();});
                auto &job=jobs[(head+queued)%jobs.size()];
                std::memcpy(job.words,c,sizeof c);
                job.peek=peek;
                if(peek) std::memcpy(job.next,next,sizeof next);
                ++queued;
            } else run_command(c,peek ? next : nullptr,lk);""")
gsp=gsp.replace("        uint8_t index = q[0], count = q[1];\n        for (uint8_t i", """        uint8_t index = q[0], count = q[1];
        if(asyncGraphics()) {
            if(count>15) fatal("Invalid GX queue size");
            if(queued+count>jobs.size())
                gxWake.wait(lk,[&]{return queued+count<=jobs.size() || workerFailed || nx_stopping;});
            if(workerFailed || nx_stopping) throw GuestStop{};
        }
        for (uint8_t i""")
gsp=gsp.replace("        q[1] = 0;\n    }\n\n    void handle", """        q[1] = 0;
        if(asyncGraphics() && count) gxWake.notify_one();
    }

    void handle""")
gsp=gsp.replace(' != nullptr; hold) {',' != nullptr; hold || asyncGraphics()) {')
assert "hold || asyncGraphics()" in gsp and "queued+count<=jobs.size()" in gsp and "gxWake.notify_one();" in gsp
at = "lcd[screen] = {info[1], info[3], info[4]};"
if gsp.count(at) != 1:
    raise ValueError("Unexpected GSP implementation")
(out / "gsp.cpp").write_text('extern "C" void nx_flip();\n' + gsp.replace(at,
    "if (!screen && info[1] && info[1] != lcd[screen].addr) nx_flip();\n        " + at))
