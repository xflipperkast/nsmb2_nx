#include <deko3d.hpp>
#include "log.h"
#include <atomic>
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
struct Compute {
    static void debug(void *, const char *context, DkResult result, const char *message) {
        if (FILE *f = fopen("sdmc:/switch/nsmb2_nx/gpu.log", "a")) {
            fprintf(f, "%s (%d) %s\n", context ? context : "", int(result), message ? message : "");
            fclose(f);
        }
    }
    dk::UniqueDevice device = dk::DeviceMaker{}.setCbDebug(debug).create();
    dk::UniqueMemBlock code = dk::MemBlockMaker{device, 0x100000}
        .setFlags(DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code).create();
    dk::UniqueMemBlock commands = dk::MemBlockMaker{device, 0x200000}.create();
    dk::UniqueMemBlock stamps = dk::MemBlockMaker{device, 0x1000}.create();
    dk::UniqueMemBlock images = dk::MemBlockMaker{device, 0x1000000}
        .setFlags(DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image).create();
    dk::UniqueMemBlock linear = dk::MemBlockMaker{device, 0x800000}
        .setFlags(DkMemBlockFlags_GpuCached).create();
    dk::UniqueMemBlock data = dk::MemBlockMaker{device, 0x1000000}
        .setFlags(DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached).create();
    dk::UniqueCmdBuf cmd = dk::CmdBufMaker{device}.create();
    dk::UniqueQueue queue = dk::QueueMaker{device}.setPerWarpScratchMemorySize(0x4000).create();
    dk::Shader shader, vertex, fragment, unpack, pack;
    bool load() {
        return loadShader(shader,"romfs:/raster.dksh",0) &&
               loadShader(vertex,"romfs:/native.dksh",0x40000) &&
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
#include "graphics.inc"
struct CachedBatch {
    std::vector<uint32_t> input;
    std::vector<uint8_t> color, depth;
    std::vector<uint32_t> records;
    uint64_t stamp=0;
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
extern "C" void deko_stop() { gpu.reset(); }
extern "C" unsigned deko_count(bool accelerated) {
    return (accelerated ? gpuTris : cpuTris).exchange(0);
}
void count_cpu(unsigned n) { cpuTris += n; }
void gpu_profile(FILE *f) {
    fprintf(f, " gpu_ms=%.2f",gpuNs.exchange(0)/1e6);
    fprintf(f, " graphics=%u compute=%u",hardwareTris.exchange(0),computeTris.exchange(0));
    fprintf(f, " reused=%u tiles=%u", reused.exchange(0),reusedTiles.exchange(0));
    fprintf(f, " jobs=%lld MB=%.2f upload=%.1f wait=%.1f read=%.1f",
            calls.exchange(0), totalBytes.exchange(0)/1e6,
            upload.exchange(0)/1e6, wait.exchange(0)/1e6, download.exchange(0)/1e6);
}

bool dispatch_tiles(const Words &words, const Words &records, uint8_t *color, size_t cb, uint8_t *depth, size_t db, unsigned tris) {
    auto &g = *gpu;
    auto p = static_cast<uint32_t *>(g.data.getCpuAddr());
    if (g.queue.isInErrorState()) return false;
    // The packet contains every texture, target, uniform and triangle. Reuse
    // requires an exact match, including the initial depth and stencil values.
    static CachedBatch cache[16];
    bool cacheable=words.size() <= 0x180000;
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
    if (cacheable && hit.input==words) {
        if (cb) memcpy(color,hit.color.data(),cb);
        if (db) memcpy(depth,hit.depth.data(),db);
        reused += tris;
        return true;
    }
    using namespace std::chrono;
    auto start = steady_clock::now();
    memcpy(p, words.data(), words.size() * sizeof(uint32_t));
    if(!words[7] && cacheable && recent) restore_tiles(*recent,words,records,p);
    g.data.flushCpuCache(0, (words.size()*4+63)&~63u);
    g.cmd.clear();
    g.cmd.addMemory(g.commands, 0, g.commands.getSize());
    g.cmd.reportCounter(DkCounter_Timestamp,g.stamps.getGpuAddr());
    if(words[7]) {
        drawGraphics(g,words,records);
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
    auto submitted = steady_clock::now();
    g.queue.submitCommands(g.cmd.finishList());
    g.queue.waitIdle();
    auto done = steady_clock::now();
    if (g.queue.isInErrorState()) fatal("deko3d draw failed");
    auto stamps=static_cast<volatile uint64_t*>(g.stamps.getCpuAddr());
    gpuNs+=dkTimestampToNs(stamps[3]-stamps[1]);
    // The CPU has not dirtied these cache lines since submission.
    g.data.flushCpuCache(0, (words[0]*4+cb+db+63)&~63u);
    if (cb) memcpy(color, p + words[0], cb);
    if (db) memcpy(depth, p + words[1], db);
    if (cacheable) {
        hit.input=words;
        hit.records=records;
        if (cb) hit.color.assign(color,color+cb);
        if (db) hit.depth.assign(depth,depth+db);
    }
    upload += duration_cast<nanoseconds>(submitted-start).count();
    wait += duration_cast<nanoseconds>(done-submitted).count();
    download += duration_cast<nanoseconds>(steady_clock::now()-done).count();
    totalBytes += words.size()*4;
    ++calls;
    gpuTris += tris;
    return true;
}

