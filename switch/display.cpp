#include "video/gpu/gpu.h"
#include "frontend/frontend.h"
#include "log.h"
#include <cstring>
#include <mutex>
#include <chrono>
#include <atomic>

// Clockwork's software PICA renderer owns all surfaces in guest memory.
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
std::mutex lock;
frontend::Input controls;
uint32_t top[240][400], bottom[240][320];
bool ready;
std::atomic<unsigned> flips{};
}

extern "C" void nx_flip() { ++flips; }
extern "C" void record_fps() {
    using namespace std::chrono;
    static auto start = steady_clock::now();
    auto now = steady_clock::now();
    double seconds = duration<double>(now - start).count();
    if (seconds < 5) return;
    unsigned frames = flips.exchange(0);
    start = now;
    if (FILE *f = fopen("sdmc:/switch/nsmb2_nx/fps.log", "a")) {
        fprintf(f, "%.2f top flips/s over %.2fs\n", frames / seconds, seconds);
        fclose(f);
    }
}

namespace frontend {
void present(int screen, const uint8_t *rgba, int width, int height) {
    if (height != 240 || width != (screen ? 320 : 400)) fatal("Unexpected LCD shape %dx%d", width, height);
    std::lock_guard guard(lock);
    void *dst = screen ? (void *)bottom : (void *)top;
    size_t bytes = screen ? sizeof bottom : sizeof top;
    if (!memcmp(dst, rgba, bytes)) return;
    memcpy(dst, rgba, bytes);
    ready = true;
}
void present_gpu(int, SDL_GPUTexture *, int, int) { fatal("Unexpected hardware framebuffer"); }
void play_audio(const int16_t *, int) {}
Input input() {
    std::lock_guard guard(lock);
    return controls;
}
}

extern "C" bool update_controls(uint32_t buttons, int x, int y, int tx, int ty) {
    std::lock_guard guard(lock);
    controls.buttons = buttons;
    controls.circle_x = x * 156 / 32768;
    controls.circle_y = y * 156 / 32768;
    controls.touching = tx >= 880 && tx < 1200 && ty >= 240 && ty < 480;
    if (controls.touching) {
        controls.touch_x = tx - 880;
        controls.touch_y = ty - 240;
    }
    return ready;
}

extern "C" void draw_lcd(uint8_t *pixels, uint32_t stride) {
    std::lock_guard guard(lock);
    for (int y = 0; y < 240; ++y) {
        auto row = reinterpret_cast<uint32_t *>(pixels + (120 + 2 * y) * stride) + 40;
        for (int x = 0; x < 400; ++x) row[x * 2] = row[x * 2 + 1] = top[y][x];
        memcpy(row + stride / 4, row, 800 * 4);
        memcpy(pixels + (240 + y) * stride + 880 * 4, bottom[y], 320 * 4);
    }
    ready = false;
}
