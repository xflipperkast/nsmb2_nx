#include <deko3d.hpp>
#include "log.h"
#include "texture_sources.h"
#include "render_scale.h"
#include "settings.h"
#include "video/color.h"
#include <atomic>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>
#include <algorithm>
#include <unordered_map>

// The shader reads one ordered list of primitive indices per 8x8 tile.
// The first two ranges contain the guest's tiled color and depth buffers.
namespace {
constexpr unsigned hdBytes=832*512*4;
unsigned hdSlot=3;
// Latch the manual choice across a split pass and its final transfer.
static unsigned passScale=topScale;
static bool passWide,sourceWide,lcdWide[3]{};
static std::atomic<unsigned> frames2{};
static std::atomic<unsigned> frames4{},fallbackTransfers{},noDrawTransfers{};
static bool drewLCD=false;
const uint8_t *hdSource=nullptr;
struct Compute {
    static void debug(void *, const char *context, DkResult result, const char *message) {
        if (FILE *f = fopen("sdmc:/switch/nsmb2_nx/gpu.log", "a")) {
            fprintf(f, "%s (%d) %s\n", context ? context : "", int(result), message ? message : "");
            fclose(f);
        }
    }
    dk::UniqueDevice device = dk::DeviceMaker{}.setCbDebug(debug).create();
    dk::UniqueMemBlock code = dk::MemBlockMaker{device, 0x3a0000}
        .setFlags(DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code).create();
    dk::UniqueMemBlock commands = dk::MemBlockMaker{device, 0x200000}.create();
    dk::UniqueMemBlock stamps = dk::MemBlockMaker{device, 0x1000}.create();
    dk::UniqueMemBlock sky = dk::MemBlockMaker{device,0x400000}.create();
    dk::UniqueMemBlock images = dk::MemBlockMaker{device, 0x1000000}
        .setFlags(DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image).create();
    dk::UniqueMemBlock hd = dk::MemBlockMaker{device, 5*hdBytes}
        .setFlags(DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached).create();
    dk::UniqueMemBlock linear = dk::MemBlockMaker{device, 0x800000}
        .setFlags(DkMemBlockFlags_GpuCached).create();
    dk::UniqueMemBlock data = dk::MemBlockMaker{device, 0x1000000}
        .setFlags(DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached).create();
    dk::UniqueCmdBuf cmd = dk::CmdBufMaker{device}.create();
    dk::UniqueQueue queue = dk::QueueMaker{device}.setPerWarpScratchMemorySize(0x4000).create();
    dk::UniqueMemBlock texels = dk::MemBlockMaker{device, 0x4000000}
        .setFlags(DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image).create();
    dk::UniqueMemBlock descriptors = dk::MemBlockMaker{device, 0x440000}
        .setFlags(DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached).create();
    // During a 4x split the first draw owns its entire command stream,
    // descriptors and packet until the fence. The second list can record
    // against the same targets, but must wait before reusing timestamps.
    dk::UniqueMemBlock nextCommands, nextData, nextDescriptors;
    bool rotatePacket() {
        if(!nextCommands) {
            nextCommands=dk::MemBlockMaker{device,commands.getSize()}.create();
            nextData=dk::MemBlockMaker{device,data.getSize()}
                .setFlags(DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached).create();
            nextDescriptors=dk::MemBlockMaker{device,descriptors.getSize()}
                .setFlags(DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached).create();
        }
        if(!nextCommands || !nextData || !nextDescriptors) return false;
        std::swap(commands,nextCommands);
        std::swap(data,nextData);
        std::swap(descriptors,nextDescriptors);
        return true;
    }
    dk::Fence complete;
    dk::Shader decode, sampled, load16, store16, store4x;
    dk::Shader shader, vertex, litVertex, modelVertex, meshVertex, fragment, unpack, pack;
    std::vector<dk::Shader> programs;
    bool loadPrograms() {
        FILE *file=fopen("romfs:/tev.bin","rb");
        if(!file) return false;
        uint32_t count=0,offset=0x100000;
        bool ok=fread(&count,4,1,file)==1 && count>0 && count<=512;
        if(ok) programs.resize(count);
        for(unsigned i=0;ok && i<count;++i) {
            uint32_t bytes=0;
            ok=fread(&bytes,4,1,file)==1 && bytes>=24 && bytes<=0x20000;
            if(!ok) break;
            std::vector<uint32_t> blob((bytes+3)/4);
            ok=fread(blob.data(),bytes,1,file)==1;
            uint32_t control=blob[2],size=blob[3];
            if(!ok || control<24 || control>bytes || size>bytes-control || size>0x300000-offset) {
                ok=false; break;
            }
            memcpy(static_cast<char*>(code.getCpuAddr())+offset,
                   reinterpret_cast<const char*>(blob.data())+control,size);
            dk::ShaderMaker{code,offset}.setControl(blob.data()).initialize(programs[i]);
            offset+=(size+255)&~255u;
        }
        fclose(file);
        return ok;
    }
    bool load() {
        return loadPrograms() && loadShader(decode,"romfs:/DECODE.dksh",0xc0000) &&
               loadShader(sampled,"romfs:/SAMPLERS.dksh",0xe0000) &&
               loadShader(shader,"romfs:/raster.dksh",0) &&
               loadShader(vertex,"romfs:/native.dksh",0x40000) &&
               loadShader(litVertex,"romfs:/lit.dksh",0x20000) &&
               loadShader(modelVertex,"romfs:/model.dksh",0x300000) &&
               loadShader(meshVertex,"romfs:/mesh.dksh",0x320000) &&
               loadShader(load16,"romfs:/LOAD16.dksh",0x340000) &&
               loadShader(store4x,"romfs:/STORE4X.dksh",0x380000) &&
               loadShader(store16,"romfs:/STORE16.dksh",0x360000) &&
               loadShader(fragment,"romfs:/GRAPHICS.dksh",0x60000) &&
               loadShader(unpack,"romfs:/IMPORT.dksh",0x80000) &&
               loadShader(pack,"romfs:/EXPORT.dksh",0xa0000);
    }
    bool loadShader(dk::Shader &target,const char *path,unsigned offset) {
        FILE *f = fopen(path, "rb");
        if (!f) return false;
        uint32_t header[6];
        bool ok = fread(header, sizeof header, 1, f) == 1 &&
                  header[2] >= sizeof header && header[2] < 65536 && header[3] < 0x1f000;
        if (ok) {
            rewind(f);
            std::vector<uint8_t> control(header[2]);
            ok = fread(control.data(), header[2], 1, f) && fread(static_cast<char*>(code.getCpuAddr())+offset, header[3], 1, f);
            if (ok) dk::ShaderMaker{code, offset}.setControl(control.data()).initialize(target);
        }
        fclose(f);
        return ok;
    }
};
std::unique_ptr<Compute> gpu;
std::atomic<unsigned> gpuTris{}, cpuTris{};
std::atomic<long long> upload{}, wait{}, download{}, totalBytes{}, calls{};
std::atomic<unsigned> reused{};
std::atomic<unsigned> reusedTiles{};
std::atomic<unsigned> hardwareTris{},computeTris{};
std::atomic<long long> gpuNs{};
#include "textures.inc"
static std::atomic<unsigned> combinedDraws{},diffuseDraws{};
static std::atomic<unsigned> meshInputs{}, specialized{}, generic{}, compactDraws{};
#include "tev.inc"
// One graphics producer publishes immutable combiner words. The profiler
// writes only unseen runtime signatures, never constants or texture data.
struct MissingMaterial {
    unsigned count;
    std::array<unsigned,24> code;
};
static MissingMaterial missing[256];
static std::atomic<unsigned> published{};
static void note_material(const unsigned *p,unsigned n) {
    auto end=published.load(std::memory_order_relaxed);
    if(!n || n>6 || end>=std::size(missing)) return;
    MissingMaterial item{n,{}};
    for(unsigned j=0;j<n;j++) memcpy(item.code.data()+4*j,p+5*j,16);
    for(unsigned j=0;j<end;j++)
        if(missing[j].count==n && missing[j].code==item.code) return;
    missing[end]=item;
    published.store(end+1,std::memory_order_release);
}
static void save_materials() {
    static unsigned written=0;
    auto end=published.load(std::memory_order_acquire);
    if(written==end) return;
    if(auto f=fopen("sdmc:/switch/nsmb2_nx/missing-tev.txt","a")) {
        for(;written<end;written++) {
            const auto &item=missing[written];
            for(unsigned k=0;k<4*item.count;k++)
                fprintf(f,"%x%c",item.code[k],k+1==4*item.count?'\n':' ');
        }
        fclose(f);
    }
}
static std::atomic<unsigned> mergedPasses{},cleared{},noImport{},zClears{};
static std::atomic<unsigned> fixedDepth{};
static std::atomic<long long> savedBytes{},setupNs{},drawNs{},packNs{};
static bool grabSky,skyPending,skyContinue,skyQueued;
#include "graphics.inc"
struct CachedBatch {
    std::vector<uint32_t> input;
    std::vector<uint8_t> color, depth;
    std::vector<uint32_t> records;
    uint64_t stamp=0;
    bool external=false;
};

// Each record spans the draw state and its texture descriptors, followed by
// consecutive fixed-size triangle records. Textures may be shared across draws.
using Words = std::vector<uint32_t>;
static void restore_tiles(const CachedBatch &old,const Words &w,const Words &records,uint32_t *p) {
    const auto &last=old.input;
    if (last.empty() || memcmp(last.data(),w.data(),8*4)) return;
    const unsigned count=w[2]*w[3]/64;
    auto equal=[&](unsigned at,unsigned end) {
        return end<=last.size() && end<=w.size() && !memcmp(&w[at],&last[at],(end-at)*4);
    };
    // A clipped triangle can shift all following offsets. Compare the
    // referenced data in tile order, allowing relocation within the packet.
    std::unordered_map<unsigned,unsigned> textures, previous;
    auto sizes=[](auto &map,const Words &r) {
        for(size_t i=0;i<r.size();i+=4)
            if(!r[i+2]) map.emplace(r[i],r[i+1]-r[i]);
    };
    sizes(textures,records);
    sizes(previous,old.records);
    std::unordered_map<uint64_t,bool> comparisons;
    auto matches=[&](unsigned a,unsigned b,unsigned len) {
        return a+len<=w.size() && b+len<=last.size() && !memcmp(w.data()+a,last.data()+b,len*4);
    };
    auto key=[](unsigned a,unsigned b) { return (uint64_t(a)<<32)|b; };
    auto state_equal=[&](unsigned a,unsigned b) {
        unsigned s=w[a],t=last[b],d=w[a+1],e=last[b+1];
        if(!matches(s,t,27+(w[s+13]?128:0)) || !matches(d+24,e+24,w[s]*5)) return false;
        for(unsigned k=0;k<24;k+=8) {
            if(!matches(d+k+1,e+k+1,7)) return false;
            unsigned x=w[d+k],y=last[e+k];
            if(!x && !y) continue;
            if(!x || !y) return false;
            auto [it,inserted]=comparisons.try_emplace(key(x,y),false);
            if(inserted) {
                unsigned len=textures.at(x);
                it->second=len==previous.at(y) && matches(x,y,len);
            }
            if(!it->second) return false;
        }
        return true;
    };
    auto same=[&](unsigned a,unsigned b) {
        auto [it,inserted]=comparisons.try_emplace(key(w[a],last[b]),false);
        // Inserting texture results may rehash the table. References stay valid.
        bool &ok=it->second;
        if(inserted) ok=state_equal(a,b);
        return ok && matches(a+2,b+2,w[w[a]+12]?62:56);
    };
    unsigned skipped=0;
    for(unsigned i=0;i<count;++i) {
        unsigned start=w[8+i],n=w[9+i]-start,prev=last[8+i];
        if(!n || last[9+i]-prev!=n) continue;
        unsigned j=0;
        while(j<n && same(w[start+j],last[prev+j])) ++j;
        if (j!=n) continue;
        unsigned row=w[2]/8, tile=(w[3]/8-1-i/row)*row+i%row;
        unsigned cb=w[5]*16,db=w[6]*16,c=w[0]+tile*cb,z=w[1]+tile*db;
        if ((cb && !equal(c,c+cb)) || (db && !equal(z,z+db))) continue;
        if(cb) memcpy(p+c,old.color.data()+tile*cb*4,cb*4);
        if(db) memcpy(p+z,old.depth.data()+tile*db*4,db*4);
        p[8+i]|=0x80000000u;
        ++skipped;
    }
    reusedTiles+=skipped;
}
}

extern "C" bool deko_start() {
    gpu = std::make_unique<Compute>();
    if (!gpu->load()) return false;
    auto &g = *gpu;
    uint32_t *p = static_cast<uint32_t *>(g.data.getCpuAddr());
    memset(p, 0, 72 * sizeof(*p));
    g.data.flushCpuCache(0, 320);
    g.cmd.addMemory(g.commands, 0, g.commands.getSize());
    g.cmd.bindShaders(DkStageFlag_Compute, {&g.shader});
    g.cmd.bindStorageBuffer(DkStage_Compute, 0, g.data.getGpuAddr(), g.data.getSize());
    g.cmd.dispatchCompute(1, 1, 1);
    g.queue.submitCommands(g.cmd.finishList());
    g.queue.waitIdle();
    if (g.queue.isInErrorState()) return false;
    g.data.flushCpuCache(0, 320);
    for (unsigned i=0; i<64; ++i) if (p[8+i] != i+17) return false;
    Compute::debug(nullptr, "compute", DkResult_Success, "64 writes passed");
    return true;
}
extern "C" void deko_stop() { save_materials(); gpu.reset(); }
extern "C" unsigned deko_count(bool accelerated) {
    return (accelerated ? gpuTris : cpuTris).exchange(0);
}
void count_cpu(unsigned n) { cpuTris += n; }
static std::atomic<unsigned> projected{}, indexedReuse{}, deferred{};
static std::atomic<unsigned> lightHits{},lightCalls{};
void count_lighting(unsigned hits,unsigned calls) {
    lightHits+=hits;
    lightCalls+=calls;
}
void count_merge(unsigned n) { mergedPasses+=n; }
static std::atomic<unsigned> monoPasses{},pairs16{},keptColor{},keptDepth{};
static std::atomic<unsigned> predictedPairs{},badPairs{};
void count_prediction(bool ok) {
    ++predictedPairs;
    if(!ok) ++badPairs;
}
void count_mono() { ++monoPasses; }
static std::atomic<unsigned> scanJobs{},otherJobs{},drawsTop{},drawsOther{};
void gpu_profile(FILE *f) {
    save_materials();
    fprintf(f," predicted=%u mismatch=%u",predictedPairs.exchange(0),badPairs.exchange(0));
    fprintf(f," scale=%u adaptive=0 frames2=%u frames4=%u lcdFallback=%u lcdNoDraw=%u",settings_scale(),frames2.exchange(0),frames4.exchange(0),fallbackTransfers.exchange(0),noDrawTransfers.exchange(0));
    fprintf(f," scanJobs=%u otherJobs=%u topTri=%u otherTri=%u",scanJobs.exchange(0),otherJobs.exchange(0),drawsTop.exchange(0),drawsOther.exchange(0));
    fprintf(f," mono=%u mesh_inputs=%u",monoPasses.exchange(0),meshInputs.exchange(0));
    fprintf(f," fixed_z=%u",fixedDepth.exchange(0));
    fprintf(f," pairs16=%u kept_c=%u kept_z=%u",pairs16.exchange(0),keptColor.exchange(0),keptDepth.exchange(0));
    fprintf(f, " merged=%u clear=%u zclear=%u noimport=%u pre_ms=%.2f draw_ms=%.2f export_ms=%.2f",
            mergedPasses.exchange(0),cleared.exchange(0),zClears.exchange(0),noImport.exchange(0),
            setupNs.exchange(0)/1e6,drawNs.exchange(0)/1e6,packNs.exchange(0)/1e6);
    fprintf(f, " light_hits=%u light_total=%u",lightHits.exchange(0),lightCalls.exchange(0));
    fprintf(f," combined=%u diffuse=%u",combinedDraws.exchange(0),diffuseDraws.exchange(0));
    fprintf(f, " compact=%u direct=%u generic=%u",compactDraws.exchange(0),specialized.exchange(0),generic.exchange(0));
    fprintf(f, " index_reuse=%u projected=%u pipelined=%u",indexedReuse.exchange(0),projected.exchange(0),deferred.exchange(0));
    fprintf(f, " gpu_ms=%.2f",gpuNs.exchange(0)/1e6);
    fprintf(f, " decode_tiles=%u unchanged_tiles=%u",decodeTiles.exchange(0),unchangedTiles.exchange(0));
    fprintf(f, " skipped_MB=%.2f",savedBytes.exchange(0)/1e6);
    fprintf(f, " sampled=%u decoded=%u",sampledDraws.exchange(0),decodedTextures.exchange(0));
    fprintf(f, " graphics=%u compute=%u",hardwareTris.exchange(0),computeTris.exchange(0));
    fprintf(f, " reused=%u tiles=%u", reused.exchange(0),reusedTiles.exchange(0));
    fprintf(f, " jobs=%lld MB=%.2f upload=%.1f wait=%.1f read=%.1f",
            calls.exchange(0), totalBytes.exchange(0)/1e6,
            upload.exchange(0)/1e6, wait.exchange(0)/1e6, download.exchange(0)/1e6);
}

// A single in-flight packet owns the staging buffer until a dependency,
// the next submission, or the end of the PICA list. No guest pointers
// survive the completion interrupt.
struct PendingDraw {
    uint8_t *color,*depth;
    size_t cb,db;
    uint32_t co,zo;
    CachedBatch *cache;
    bool graphics,directDepth,intermediate;
};
static PendingDraw pending{};
// The bottom LCD pass can overwrite staging without binding depth.
// Preserve just the comparison bytes for the still-resident top Z16.
static std::vector<uint8_t> directZ;

void count_indexed(unsigned n) { indexedReuse+=n; }
void count_projected(unsigned n) { projected+=n; }

static void retire_draw(bool continuing) {
    if(!pending.cb && !pending.db) return;
    auto &g=*gpu;
    auto [color,depth,cb,db,co,zo,cache,graphics,directDepth,intermediate]=pending;
    auto p=static_cast<uint32_t*>(g.data.getCpuAddr());
    using namespace std::chrono;
    auto before=steady_clock::now();
    if(g.complete.wait()!=DkResult_Success) fatal("deko3d fence failed");
    if(skyPending){
        skyPending=false;
        course_capture_ready(static_cast<const uint16_t*>(g.sky.getCpuAddr()));
    }
    auto done = steady_clock::now();
    if (g.queue.isInErrorState()) fatal("deko3d draw failed");
    auto stamps=static_cast<volatile uint64_t*>(g.stamps.getCpuAddr());
    gpuNs+=dkTimestampToNs(stamps[3]-stamps[1]);
    if(graphics) {
        setupNs+=dkTimestampToNs(stamps[5]-stamps[1]);
        drawNs+=dkTimestampToNs(stamps[7]-stamps[5]);
        packNs+=dkTimestampToNs(stamps[3]-stamps[7]);
    }
    wait+=duration_cast<nanoseconds>(done-before).count();
    pending={};
    // An immediate continuation renders into the same images. No guest
    // read has intervened, so only the final pass needs a CPU copy.
    if(continuing) return;
    if(intermediate) {
        g.cmd.clear();
        g.cmd.addMemory(g.commands,0,g.commands.getSize());
        exportIntermediate(g,db!=0);
        g.cmd.barrier(DkBarrier_Primitives,0);
        g.queue.submitCommands(g.cmd.finishList());
        g.queue.signalFence(g.complete,true);
        g.queue.flush();
        if(g.complete.wait()!=DkResult_Success || g.queue.isInErrorState())
            fatal("Intermediate export failed");
    }
    // The CPU has not dirtied these cache lines since submission.
    unsigned begin=co*4&~63u;
    g.data.flushCpuCache(begin, ((co*4+cb+db+63)&~63u)-begin);
    if (cb) memcpy(color, p + co, cb);
    if (db) memcpy(depth, p + zo, db);
    if(db && graphics && !cache && directDepth) directZ.assign(depth,depth+db);
    if (cache) {
        auto &hit=*cache;
        if (cb) hit.color.assign(color,color+cb);
        if (db) hit.depth.assign(depth,depth+db);
    }
    download+=duration_cast<nanoseconds>(steady_clock::now()-done).count();
}

void finish_draw() { retire_draw(false); }

void sync_source(const void *src,size_t bytes) {
    auto overlaps=[&](uint8_t *ptr,size_t len) {
        return len && uintptr_t(src)<uintptr_t(ptr)+len && uintptr_t(ptr)<uintptr_t(src)+bytes;
    };
    if(overlaps(pending.color,pending.cb) || overlaps(pending.depth,pending.db)) finish_draw();
}

// Swap ownership with the destination LCD after the transfer fence.
// Only the free slot is writable by the next graphics job.
static unsigned hdLcd[3]={0,1,2};
static bool hdValid[3]{};
// A fifth slot keeps the frontend's current frame pinned even if the
// guest reuses its LCD address before draw_lcd has taken the lock.
static unsigned displayed=5, spare=4;
static int hdIndex(unsigned addr) {
    switch(addr) {
        case 0x1f000000: return 0;
        case 0x1f034000: return 1;
        case 0x1f300000: return 2;
        default: return -1;
    }
}
void hdTransfer(const uint8_t *src,unsigned dst,bool match) {
    bool drew=drewLCD;
    drewLCD=false;
    int i=hdIndex(dst);
    if(i<0) return;
    hdValid[i]=match && src && src==hdSource;
    if(match && !hdValid[i]) {
        ++fallbackTransfers;
        if(!drew) ++noDrawTransfers;
    }
    if(hdValid[i]) {
        finish_draw();
        lcdWide[i]=sourceWide;
        if(passScale==4) ++frames4; else ++frames2;
        if(hdLcd[i]==displayed) {
            std::swap(hdSlot,spare);
            std::swap(spare,hdLcd[i]);
        } else std::swap(hdSlot,hdLcd[i]);
        hdSource=nullptr;
    }
}
// The LCD slot stays pinned under the display lock. Invalidate once on
// consumption so the renderer can start the next list immediately.
void syncHD(unsigned slot) {
    gpu->hd.flushCpuCache(slot*hdBytes,hdBytes);
}
void presentHD(const uint32_t *,unsigned,bool);
bool hdPresent(unsigned addr,unsigned stride,unsigned format) {
    unsigned offset=addr&0x3fff;
    int i=hdIndex(addr-offset);
    if(i<0 || !hdValid[i] || stride!=512 || (format&7)!=2 ||
       offset/512>16 || offset%512>32 || (offset&1)) return false;
    auto p=static_cast<const uint32_t*>(gpu->hd.getCpuAddr())+hdLcd[i]*(hdBytes/4);
    presentHD(p+(32-offset%512)*832+2*(offset/512),hdLcd[i],lcdWide[i]);
    displayed=hdLcd[i];
    return true;
}

namespace pica { extern thread_local bool intermediateLCD; }
thread_local bool topList=true;
bool asyncGraphics(){return topScale==4;}
extern "C" bool nx_async_display(){return asyncGraphics();}
bool earlyTerrain(){ return topScale==4 && topList; }
bool dispatch_tiles(Words &words, const Words &records, const TextureSources &sources, uint8_t *color, size_t cb, uint8_t *depth, size_t db, unsigned tris) {
    if(pending.cb || pending.db) ++deferred;
    // Texture reads overlapping a pending target already went through
    // sync_source. Only carry matching supersampled color and depth within a list.
    bool directPlanes=words[7] && words[0]>=words.size();
    bool native16=words[7] && words[4]==pica::FB_RGB565 && words[5]==2 && (!db || words[6]==2);
    if(native16 && db) for(size_t i=0;i<records.size();i+=4)
        if(records[i+2] && words[records[i]+16]) { native16=false; break; }
    bool continuing=pending.intermediate && directPlanes && native16 && topList &&
                    pending.color==color && pending.depth==depth && pending.cb==cb && pending.db==db;
    auto &g = *gpu;
    bool overlap=continuing && topScale==4 && g.rotatePacket();
    if(!overlap) retire_draw(continuing);
    auto p = static_cast<uint32_t *>(g.data.getCpuAddr());
    if (g.queue.isInErrorState()) return false;
    // A packet with external textures cannot be replayed by byte comparison. Reuse
    // requires an exact match, including the initial depth and stencil values.
    static CachedBatch cache[16];
    extern uint8_t *recomp_mem;
    bool mainSurface=words[2]==256 && words[3]==416 && color==recomp_mem+0x1f0b8000;
    auto planes=continuing ? 0u : clear_planes(words,color,depth);
    if(mainSurface) drewLCD=true;
    // The startup logo uses short depthless quad lists before the LCD
    // viewport registers stabilize. Supersample ambiguous splash draws.
    bool top=mainSurface && (topList || (native16 &&
        ((!db && tris<=8) || upperView(words,records))));
    if(top) { ++scanJobs; drawsTop+=tris; } else { ++otherJobs; drawsOther+=tris; }
    if(top || color==hdSource) hdSource=nullptr;
    bool cacheable=!directPlanes && words.size() <= 0x180000;
    static uint64_t serial=0;
    auto *best=&cache[0];
    CachedBatch *recent=nullptr;
    for(auto &entry:cache) {
        if(!entry.input.empty() && !memcmp(entry.input.data(),words.data(),8*4)) {
            if(entry.records==records) { best=recent=&entry; break; }
            if(!recent || recent->stamp<entry.stamp) recent=&entry;
        }
        if(entry.stamp<best->stamp) best=&entry;
    }
    auto &hit=*best;
    if(cacheable) hit.stamp=++serial;
    if (!top && cacheable && sources.ranges.empty() && !hit.external && hit.input==words) {
        if (cb) memcpy(color,hit.color.data(),cb);
        if (db) memcpy(depth,hit.depth.data(),db);
        reused += tris;
        return true;
    }
    using namespace std::chrono;
    auto start = steady_clock::now();
    // Reserve the usual output offsets even when the initial pixels can
    // be reconstructed with a hardware clear. Do not upload those planes.
    static const CachedBatch *lastColor=nullptr,*lastDepth=nullptr;
    static unsigned lastScale=0,lastZScale=0;
    if(!continuing) passScale=settings_scale();
    unsigned scale=top && native16 ? passScale : 1;
    // The previous fence made its readback visible. Compare before
    // staging overwrites the block, even when geometry size changes.
    static unsigned oldColor=0,oldBpp=0;
    bool previousDirect=oldColor && oldBpp==words[6];
    unsigned prevC=oldColor;
    oldColor=0;
    if(db && !directPlanes) directZ.clear();
    if(!words[7]) {
        memcpy(p,words.data(),words.size()*sizeof(uint32_t));
        if(cacheable && recent) restore_tiles(*recent,words,records,p);
        if(cacheable && lastDepth==&hit) lastDepth=nullptr;
        if(cacheable && lastColor==&hit) lastColor=nullptr;
    }

    g.cmd.clear();
    g.cmd.addMemory(g.commands, 0, g.commands.getSize());
    g.cmd.reportCounter(DkCounter_Timestamp,g.stamps.getGpuAddr());
    bool saveDepth=false,intermediate=false;
    if(words[7]) {
        // The native color/depth rectangle remains intact in g.images
        // through a CPU cache hit or compute-only packet. Every graphics
        // submission replaces its owning references before cache rotation.
        unsigned resident=continuing ? (db ? 3u : 1u) : 0u;
        if(native16) {
            ++pairs16;
            auto sameSize=[&](const CachedBatch *b) {
                return b && b->input[2]==words[2] && b->input[3]==words[3];
            };
            if(!continuing && directPlanes && previousDirect && lastScale==scale) {
                if(!(planes&1) && !memcmp(p+prevC,color,cb)) { ++keptColor; resident|=1; }
            }
            if(!continuing && directPlanes && db && lastZScale==scale && !(planes&2) && directZ.size()==db &&
               !memcmp(directZ.data(),depth,db)) { ++keptDepth; resident|=2; }
            if(directPlanes) {
                oldColor=words[0]; oldBpp=words[6];
            }
            if(!directPlanes && lastScale==scale && !(planes&1) && sameSize(lastColor) && lastColor->color.size()==cb &&
               !memcmp(lastColor->color.data(),words.data()+words[0],cb)) {
                ++keptColor;
                resident|=1;
            }
            if(!directPlanes && db && lastZScale==scale && !(planes&2) && sameSize(lastDepth) && lastDepth->depth.size()==db &&
               !memcmp(lastDepth->depth.data(),words.data()+words[1],db)) {
                ++keptDepth;
                resident|=2;
            }
        }
        if(db && !native16) directZ.clear();
        saveDepth=directPlanes && native16 && db;
        intermediate=scale>1 && directPlanes && pica::intermediateLCD;
        bool scanout=top && !pica::intermediateLCD;
        // Both terrain and later geometry must use the same projection.
        if(!continuing) {
            passWide=false;
            unsigned mode=settings_wide();
            if(mode && scale>1 && db && topList) {
                SceneLayers layers;
                for(size_t j=0;j+3<records.size();j+=4) if(records[j+2]) {
                    auto s=words.data()+records[j];
                    unsigned material=tev_mode(words.data()+records[j+1]+24,s[0]&255);
                    layers.observe(material,s[0]>>10,s[4],s[5]);
                }
                passWide=layers.wide(mode);
            }
        }
        if(scale>1 && scanout) { hdSource=color; sourceWide=passWide; }

        grabSky=continuing&&skyContinue;
        if(course_capture_wanted()&&course_gameplay()&&topList&&db&&native16&&
           !continuing&&scale==4&&words[2]==256&&words[3]==416){
            for(size_t j=0;j+3<records.size();j+=4) if(records[j+2]){
                auto s=words.data()+records[j];auto t=words.data()+records[j+1];
                if(tev_mode(t+24,s[0]&255)==6&&(s[0]>>10)==9&&s[4]==1){
                    grabSky=course_capture_frame();
                    break;
                }
            }
        }
        drawGraphics(g,words,records,sources,planes,native16,resident,scale,scanout,intermediate,color,depth);
        skyContinue=grabSky&&intermediate;
        grabSky=false;
        lastColor=native16 && cacheable ? &hit : nullptr;
        lastScale=scale;
        if(db) { lastDepth=lastColor; lastZScale=scale; }
        else if(cacheable && lastDepth==&hit) lastDepth=nullptr;
        hardwareTris+=tris;
    } else {
        g.cmd.bindShaders(DkStageFlag_Compute, {&g.shader});
        g.cmd.bindStorageBuffer(DkStage_Compute, 0, g.data.getGpuAddr(), g.data.getSize());
        g.cmd.dispatchCompute(words[2] / 8, words[3] / 8, 1);
        computeTris+=tris;
    }

    g.cmd.barrier(DkBarrier_Primitives,0);
    g.cmd.reportCounter(DkCounter_Timestamp,g.stamps.getGpuAddr()+16);
    if (g.queue.isInErrorState()) fatal("deko3d queue failed before submission");
    if(!words[7]) g.data.flushCpuCache(0, (words.size()*4+63)&~63u);
    auto submitted = steady_clock::now();
    if(overlap) retire_draw(true);
    skyPending=skyQueued;skyQueued=false;
    g.queue.submitCommands(g.cmd.finishList());
    g.queue.signalFence(g.complete,true);
    g.queue.flush();
    pending={color,depth,cb,db,words[0],words[1],cacheable?&hit:nullptr,words[7]!=0,saveDepth,intermediate};
    totalBytes += words.size()*4;
    if(cacheable) {
        // The submitted commands read g.data. Rotate host storage instead
        // of copying another full packet into the reuse cache.
        hit.external=!sources.ranges.empty();
        hit.input.swap(words);
        hit.records=records;
    }
    upload+=duration_cast<nanoseconds>(submitted-start).count();
    ++calls;
    gpuTris += tris;
    return true;
}
