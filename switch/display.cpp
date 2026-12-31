#include "video/gpu/gpu.h"
#include "frontend/frontend.h"
#include "log.h"
#include <cstring>
#include <mutex>
#include <thread>
#include <condition_variable>
#include <chrono>
#include <atomic>
#include <algorithm>
#include <arm_neon.h>
#include "settings.h"

// Disable Clockwork's desktop SDL_GPU backend. Switch submits at flush_draws.
namespace pica::gpu {
Costs costs;
bool active() { return false; }
int take_readback_count() { return 0; }
void take_pass_counts(int *a, int *b) { *a = *b = 0; }
void begin_list() {}
void begin_draw() {}
void end_draw() {}
void flush() {}
void triangle(const Vertex &, const Vertex &, const Vertex &) { fatal("Unexpected GPU draw"); }
bool memory_fill(uint32_t, uint32_t, uint32_t, uint32_t) { return false; }
bool display_transfer(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { return false; }
void before_cpu_read(uint32_t, uint32_t) {}
void invalidate(uint32_t, uint32_t) {}
void vblank() {}
SDL_GPUTexture *top_frame(int *, int *) { return nullptr; }
SDL_GPUTexture *lcd_frame(uint32_t, int *, int *) { return nullptr; }
}

namespace {
std::mutex lock, inputLock;
std::condition_variable lcdWake;
frontend::Input controls;
uint32_t top[240][400], bottom[240][320];
std::atomic<bool> ready{};
bool topReady,highRes;
const uint32_t *hdTop;
std::atomic<unsigned> hdShown{};
std::atomic<unsigned> shown{},late{},stalls{};
std::atomic<unsigned> flips{};
// GSP publishes top LCD swaps under the kernel lock. The display thread
// drains the interval counters without holding up the renderer for SD I/O.
std::atomic<unsigned> gap25{},gap33{},gap50{},maxGapUs{};
}

extern "C" void nx_flip() {
    using namespace std::chrono;
    static steady_clock::time_point last{};
    auto now=steady_clock::now();
    if(last!=steady_clock::time_point{}) {
        unsigned us=duration_cast<microseconds>(now-last).count();
        if(us>25000) ++gap25;
        if(us>33333) ++gap33;
        if(us>50000) ++gap50;
        unsigned prev=maxGapUs.load();
        while(prev<us && !maxGapUs.compare_exchange_weak(prev,us)) {}
    }
    last=now;
    ++flips;
}
extern "C" unsigned deko_count(bool);
void gpu_profile(FILE *);
namespace pica { extern std::atomic<unsigned> dense_indices,native_vertices, other_vertices, reused_vertices, mesh_misses, small_vertices, skin_vertices, model_vertices, model_candidates; extern std::atomic<int64_t> lookup_ns,shade_ns; }
extern "C" void nx_audio_stats(FILE *);
// Never open, flush or close an SD file on the frame presentation thread.
// Take the counters only after opening succeeds, so a busy file extends
// the measured interval instead of losing its denominator.
static std::mutex profileLock;
static std::condition_variable profileWake;
static std::thread profiler;
static bool stoppingProfile=false;
static void record_fps() {
    using namespace std::chrono;
    auto start=steady_clock::now();
    std::unique_lock guard(profileLock);
    while(!profileWake.wait_until(guard,start+seconds(5),[]{return stoppingProfile;})) {
        auto f=fopen("sdmc:/switch/nsmb2_nx/fps.log","a");
        if(!f) {
            if(profileWake.wait_for(guard,milliseconds(100),[]{return stoppingProfile;})) return;
            continue;
        }
        auto now=steady_clock::now();
        double seconds=duration<double>(now-start).count();
        unsigned frames=flips.exchange(0);
        start=now;
        fprintf(f, "%.2f top flips/s over %.2fs, %u GPU tris, %u CPU tris", frames / seconds, seconds, deko_count(true), deko_count(false));
        fprintf(f, " gap25=%u gap33=%u gap50=%u max_ms=%.2f",gap25.exchange(0),
                gap33.exchange(0),gap50.exchange(0),maxGapUs.exchange(0)/1000.);
        fprintf(f," shown=%u late=%u stalls=%u",shown.exchange(0),late.exchange(0),stalls.exchange(0));
        fprintf(f," hd=%u",hdShown.exchange(0));
        nx_audio_stats(f);
        gpu_profile(f);
        fprintf(f, " dense_indices=%u setup_ms=%.1f",pica::dense_indices.exchange(0),pica::time_setup.exchange(0)/1e6);
        fprintf(f, " models=%u candidates=%u",pica::model_vertices.exchange(0),pica::model_candidates.exchange(0));
        fprintf(f, " skin=%u lookup_ms=%.1f shade_ms=%.1f",pica::skin_vertices.exchange(0),pica::lookup_ns.exchange(0)/1e6,pica::shade_ns.exchange(0)/1e6);
        fprintf(f, " mesh_miss=%u small=%u",pica::mesh_misses.exchange(0),pica::small_vertices.exchange(0));
        fprintf(f, " vertex_reuse=%u native=%u fallback=%u", pica::reused_vertices.exchange(0), pica::native_vertices.exchange(0), pica::other_vertices.exchange(0));
        fprintf(f, " cmd=%.1f vertex=%.1f raster=%.1f transfer=%.1f ms\n", pica::time_commands.exchange(0)/1e6,
                pica::time_vertices.exchange(0)/1e6, pica::time_raster.exchange(0)/1e6, pica::time_transfer.exchange(0)/1e6);
        fclose(f);
    }
}

extern "C" void start_profile() {
    profiler=std::thread(record_fps);
}
extern "C" void stop_profile() {
    {
        std::lock_guard guard(profileLock);
        stoppingProfile=true;
    }
    profileWake.notify_one();
    if(profiler.joinable()) profiler.join();
}

void syncHD(unsigned);
static unsigned pendingSlot=5;
static std::atomic<bool> wideFrame{};
void presentHD(const uint32_t *p,unsigned slot,bool wide) {
    std::lock_guard guard(lock);
    pendingSlot=slot;
    hdTop=p;
    wideFrame=wide;
    ready=topReady=highRes=true;
    lcdWake.notify_one();
}

extern "C" void nx_audio(const int16_t *,int);
namespace frontend {
void present(int screen, const uint8_t *rgba, int width, int height) {
    if (height != 240 || width != (screen ? 320 : 400)) fatal("Unexpected LCD shape %dx%d", width, height);
    std::lock_guard guard(lock);
    void *dst = screen ? (void *)bottom : (void *)top;
    size_t bytes = screen ? sizeof bottom : sizeof top;
    if ((screen || !highRes) && !memcmp(dst, rgba, bytes)) return;
    if(!screen) { highRes=false; wideFrame=false; }
    memcpy(dst, rgba, bytes);
    if(!screen) topReady=true;
    ready = true;
    lcdWake.notify_one();
}
void present_gpu(int, SDL_GPUTexture *, int, int) { fatal("Unexpected hardware framebuffer"); }
void play_audio(const int16_t *samples,int frames) { nx_audio(samples,frames); }
Input input() {
    std::lock_guard guard(inputLock);
    return controls;
}
}

// Wake on a published LCD instead of quantizing presentation to the
// input polling interval. Keep polling while the picture is stationary.
extern "C" void wait_lcd() {
    std::unique_lock guard(lock);
    lcdWake.wait_for(guard,std::chrono::milliseconds(2),[]{return ready.load();});
}

static bool tickCounter(bool frame);
extern "C" bool update_controls(uint32_t buttons, int x, int y, int tx, int ty) {
    std::lock_guard guard(inputLock);
    controls.buttons = buttons;
    controls.circle_x = x * 156 / 32768;
    controls.circle_y = y * 156 / 32768;
    auto r=screen_bounds(1);
    controls.touching = !wideFrame && tx>=r.x && tx<r.x+r.w && ty>=r.y && ty<r.y+r.h;
    if (controls.touching) {
        controls.touch_x = (tx-r.x)*320/r.w;
        controls.touch_y = (ty-r.y)*240/r.h;
    }
    return ready || (!menu && tickCounter(false));
}

// The libnx RGBA8 framebuffer uses 128-row blocks of 16x8 pixel GOBs.
// Each 64-byte sector holds two rows of eight pixels, in 4-pixel strips.
// All three LCD rectangles are aligned to complete sectors.
template<bool doublePixels>
static void blit(uint8_t *pixels,unsigned stride,unsigned left,unsigned topY,
                 const uint32_t *src,unsigned pitch,unsigned width,unsigned height) {
    for(unsigned y=topY;y<topY+height;y+=8) {
        auto block=pixels+(y&~127u)*stride+(y&120u)*64;
        for(unsigned x=0;x<width;x+=8) {
            unsigned column=left+x;
            auto out=block+(column/16)*8192+(column&8)*32;
            auto row=src+((y-topY)*pitch+x)/(doublePixels?2:1);
            for(unsigned k=0;k<4;k++,out+=64) {
                if constexpr(doublePixels) {
                    uint32_t pair[4]={row[0],row[0],row[1],row[1]};
                    memcpy(out,pair,16);
                    memcpy(out+16,pair,16);
                    uint32_t right[4]={row[2],row[2],row[3],row[3]};
                    memcpy(out+32,right,16);
                    memcpy(out+48,right,16);
                    row+=pitch;
                } else {
                    memcpy(out,row,16);
                    memcpy(out+16,row+pitch,16);
                    memcpy(out+32,row+4,16);
                    memcpy(out+48,row+pitch+4,16);
                    row+=pitch*2;
                }
            }
        }
    }
}

// RGBA8 block-linear pixel address, including unaligned overlay edges.
static inline uint32_t &pixel(uint8_t *dst,unsigned stride,unsigned x,unsigned y){
    unsigned offset=(y&~127u)*stride+(x>>4)*8192+(y&120)*64+(x&8)*32+
                    (y&6)*32+(x&4)*8+(y&1)*16+(x&3)*4;
    return *reinterpret_cast<uint32_t*>(dst+offset);
}
static uint32_t mixPixels(uint32_t a,uint32_t b,unsigned f){
    uint32_t rb=0x00ff00ff;
    return ((((a&rb)*(256-f)+(b&rb)*f)>>8)&rb) |
           (((((a>>8)&rb)*(256-f)+((b>>8)&rb)*f))&~rb);
}
// Five resolved pixels map to eight display pixels. The two vector
// loads stay within the padded 832-pixel row even in the final group.
static inline void wideRow(uint8_t *dst,const uint32_t *src){
#ifdef __aarch64__
    const uint8x16_t left={0,1,2,3,0,1,2,3,4,5,6,7,8,9,10,11};
    const uint8x16_t right={8,9,10,11,12,13,14,15,16,17,18,19,16,17,18,19};
    auto data=vld1q_u8_x2(reinterpret_cast<const uint8_t*>(src));
    vst1q_u8(dst,vqtbl2q_u8(data,left));
    vst1q_u8(dst+32,vqtbl2q_u8(data,right));
#else
    for(unsigned i=0;i<8;i++)
        memcpy(dst+(i/4)*32+(i%4)*4,src+(i*10+5)/16,4);
#endif
}
static void wideBlit(uint8_t *dst,unsigned stride){
    for(unsigned y=0;y<720;y+=2){
        auto a=hdTop+((2*y+1)/3)*832;
        auto b=hdTop+((2*y+3)/3)*832;
        for(unsigned x=0;x<1280;x+=8,a+=5,b+=5){
            auto out=reinterpret_cast<uint8_t*>(&pixel(dst,stride,x,y));
            wideRow(out,a);
            wideRow(out+16,b);
        }
    }
}
// Nearest-neighbor 800x480 to 1200x720. Each three output pixels
// sample two source pixels, with the center tie going to the second.
// Write directly into paired rows of the block-linear framebuffer.
template<int start>
static inline void expandEight(uint8_t *out,const uint32_t *src){
    constexpr int base=(2*start+1)/3;
    constexpr auto index=[](int byte){
        return uint8_t((((start+byte/4)*2+1)/3-base)*4+byte%4);
    };
    const uint8x16_t left={index(0),index(1),index(2),index(3),index(4),index(5),index(6),index(7),index(8),index(9),index(10),index(11),index(12),index(13),index(14),index(15)};
    const uint8x16_t right={index(16),index(17),index(18),index(19),index(20),index(21),index(22),index(23),index(24),index(25),index(26),index(27),index(28),index(29),index(30),index(31)};
    // At most three padding pixels are read from the 832-pixel stride.
    auto data=vld1q_u8_x2(reinterpret_cast<const uint8_t*>(src+base));
    vst1q_u8(out,vqtbl2q_u8(data,left));
    vst1q_u8(out+32,vqtbl2q_u8(data,right));
}
static void topOnlyBlit(uint8_t *dst,unsigned stride){
    for(unsigned y=0;y<720;y+=2){
        auto a=hdTop+((2*y+1)/3)*832;
        auto b=hdTop+((2*y+3)/3)*832;
        for(unsigned x=40;x<1240;x+=24,a+=16,b+=16){
            auto p=reinterpret_cast<uint8_t*>(&pixel(dst,stride,x,y));
            auto q=reinterpret_cast<uint8_t*>(&pixel(dst,stride,x+8,y));
            auto r=reinterpret_cast<uint8_t*>(&pixel(dst,stride,x+16,y));
            expandEight<0>(p,a);expandEight<0>(p+16,b);
            expandEight<8>(q,a);expandEight<8>(q+16,b);
            expandEight<16>(r,a);expandEight<16>(r+16,b);
        }
    }
}
static void displayScreen(uint8_t *dst,unsigned stride,int id,Screen r){
    if(!r.w)return;
    const bool hd=!id && highRes;
    const uint32_t *src=id?&bottom[0][0]:hd?hdTop:&top[0][0];
    int w=id?320:hd?800:400,h=hd?480:240,pitch=hd?832:w;
    if(w==r.w && h==r.h && !(r.x%8 || r.y%8)){
        blit<false>(dst,stride,r.x,r.y,src,pitch,w,h);
        return;
    }
    if(!option[FILTER] && r.w==2*w && r.h==2*h && !(r.x%8 || r.y%8)){
        blit<true>(dst,stride,r.x,r.y,src,pitch,r.w,r.h);
        return;
    }
    if(hd&&!option[FILTER]&&r.x==40&&!r.y&&r.w==1200&&r.h==720){
        topOnlyBlit(dst,stride);return;
    }
    int xs[PANEL_W];
    for(int x=0;x<r.w;++x)
        xs[x]=std::clamp((2*x+1)*128*w/r.w-128,0,(w-1)*256);
    for(int y=0;y<r.h;++y){
        int fy=std::clamp((2*y+1)*128*h/r.h-128,0,(h-1)*256);
        auto a=src+(fy>>8)*pitch,b=src+std::min(h-1,(fy>>8)+1)*pitch;
        auto nearRow=src+((fy+128)>>8)*pitch;
        for(int x=0;x<r.w;++x){
            int fx=xs[x],i=fx>>8,j=std::min(i+1,w-1);
            pixel(dst,stride,r.x+x,r.y+y)=option[FILTER]?
                mixPixels(mixPixels(a[i],a[j],fx&255),mixPixels(b[i],b[j],fx&255),fy&255):
                nearRow[(fx+128)>>8];
        }
    }
}

static uint32_t panel[PANEL_W*PANEL_H];
static int badge=-1;
static unsigned counterFrames;
static std::chrono::steady_clock::time_point counterStart;
static bool tickCounter(bool frame){
    using namespace std::chrono;
    auto now=steady_clock::now();
    if(counterStart==steady_clock::time_point{}) counterStart=now;
    counterFrames+=frame;
    auto elapsed=duration_cast<microseconds>(now-counterStart).count();
    if(elapsed<1000000) return false;
    fps=int((counterFrames*1000000ULL+elapsed/2)/elapsed);
    counterFrames=0;
    counterStart=now;
    return option[FPS] && badge!=fps;
}

extern "C" void draw_lcd(uint8_t *pixels, uint32_t stride,size_t bytes) {
    std::lock_guard guard(lock);
    if(highRes && pendingSlot<5) {
        syncHD(pendingSlot);
        pendingSlot=5;
    }
    // Clear stale borders on each of the two framebuffer slots only
    // when the panel, layout or badge location changes.
    static uint8_t *buffers[2]{};
    static int keys[2]={-1,-1};
    if(!buffers[0])buffers[0]=pixels;
    unsigned slot=pixels!=buffers[0];
    bool wide=highRes && wideFrame;
    int key=1024*wide+option[LAYOUT]+8*option[GAP]+64*option[SWAP]+128*option[FPS]+256*option[CORNER];
    if(!settings_wide() && option[WIDE]) key+=2048;
    if(session_cover() || (menu && editor_active())){
        static bool prepared=false;
        if(session_cover()){
            if(!prepared)course_loading(panel,course_session());
            prepared=true;
        }
        else {prepared=false;settings_draw(panel);}
        blit<false>(pixels,stride,0,0,panel,PANEL_W,PANEL_W,PANEL_H);
        keys[slot]=-1;
        badge=-1;
        counterStart={};
        counterFrames=0;
        topReady=ready=false;
        return;
    }
    if(menu || keys[slot]!=key) {
        memset(pixels,0,bytes);
        keys[slot]=menu?-1:key;
    }
    if(wide && !option[FILTER]) wideBlit(pixels,stride);
    else if(wide) displayScreen(pixels,stride,0,{0,0,1280,720});
    else {
        displayScreen(pixels,stride,0,screen_bounds(0));
        displayScreen(pixels,stride,1,screen_bounds(1));
    }
    if(menu){
        settings_draw(panel);
        for(unsigned y=0;y<PANEL_H;y++)for(unsigned x=0;x<PANEL_W;x++){
            auto &dst=pixel(pixels,stride,x,y);
            auto src=panel[y*PANEL_W+x];
            dst=(src>>24)==255?src:mixPixels(dst,src,src>>24);
        }
        badge=-1;
        counterStart={};
        counterFrames=0;
        topReady=ready=false;
        return;
    }
    tickCounter(topReady);
    if(option[FPS]){
        if(badge!=fps){settings_draw(panel);badge=fps;}
        int left=option[CORNER]&1?1172:12,topY=option[CORNER]&2?676:12;
        // Keep clear of the level timer, map counters and star coins.
        if(wide)topY=option[CORNER]&2?560:(option[CORNER]&1?100:228);
        for(unsigned y=0;y<32;y++)for(unsigned x=0;x<96;x++)
            pixel(pixels,stride,left+x,topY+y)=panel[y*PANEL_W+x];
    }
    if(topReady) {
        using namespace std::chrono;
        static auto last=steady_clock::now();
        auto now=steady_clock::now();
        auto us=duration_cast<microseconds>(now-last).count();
        if(us>25000) ++late;
        if(us>50000) ++stalls;
        last=now;
        ++shown;
        if(highRes) ++hdShown;
        topReady=false;
    }
    ready = false;
}
