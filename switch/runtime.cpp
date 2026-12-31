#include "kernel/kernel.h"
#include "game_code.h"
#include "memory.h"
#include "log.h"
#include "lifetime.h"
#include "settings.h"
#include "dump.h"
#include "platform.h"
#include <atomic>
#include <bitset>
#include <cstdarg>
#include <cstring>
#include <fstream>

namespace {
std::atomic<const char *> failure{};
std::thread guest;
char msg[512];
std::atomic_flag failed{};
constexpr uint32_t capacity = 0x20000000;
std::bitset<capacity / mem::PAGE> mapped;
}

extern "C" const char *guest_failure() { return failure.load(); }

void fatal(const char *fmt, ...) {
    if (failed.test_and_set()) throw GuestStop{};
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    failure.store(msg);
    throw GuestStop{};
}

namespace log_cfg {
bool svc, ipc, gpu, dsp, recent;
void remember(const char *, ...) {}
}

namespace game_code {
const RecompEntry *functions() { return recomp_functions; }
size_t function_count() { return recomp_function_count; }
}

namespace mem {
void commit(uint32_t addr, uint32_t size) {
    if ((addr | size) % PAGE || addr > capacity || size > capacity - addr)
        fatal("Invalid guest mapping %08x + %08x", addr, size);
    for (uint32_t a = addr; a < addr + size; a += PAGE) mapped.set(a / PAGE);
}
void decommit(uint32_t addr, uint32_t size) {
    if ((addr | size) % PAGE || addr > capacity || size > capacity - addr)
        fatal("Invalid guest release %08x + %08x", addr, size);
    memset(recomp_mem + addr, 0, size);
    for (uint32_t a = addr; a < addr + size; a += PAGE) mapped.reset(a / PAGE);
}
bool is_committed(uint32_t addr) { return addr < capacity && mapped[addr / PAGE]; }
uint8_t *ptr(uint32_t addr) {
    if (addr >= capacity) fatal("Guest address out of range %08x", addr);
    return recomp_mem + addr;
}
uint32_t read32(uint32_t addr) { return rd32(addr); }
void write32(uint32_t addr, uint32_t val) { wr32(addr, val); }
}

// Leave missing services unregistered so Clockwork reports the first unsupported IPC.
namespace hle {
void register_uds() {}
}

namespace platform {
static const std::filesystem::path base{"sdmc:/switch/nsmb2_nx"};
static bool testMode;
std::filesystem::path state_dir() { return base / (testMode ? "world-test" : "userdata"); }
std::filesystem::path game_dir(uint64_t id) { return state_dir() / std::to_string(id); }
uint64_t console_id() { return 0x4e534d42324e5801ULL; }
}

// Synthetic EU archive. Never read or patch the player's slots.
static void prepare_world_test() {
    namespace fs = std::filesystem;
    platform::testMode = settings_test_save();
    if (!platform::testMode) return;
    auto dir = platform::game_dir(dump().program_id()) / "save";
    fs::create_directories(dir);
    uint8_t data[0x2838]{0x20,0,0,0,0,0,0,0,0,0x30,0x32,0x43,0x21,0xfd,0xff,0xff};
    auto slot = data + 0x18;
    for (unsigned i=0; i<3; ++i) {
        for (unsigned half : {0u,0x528u}) {
            auto s = slot + i*0xa54 + half;
            s[4]=5;
            s[7]=9;
            s[10]=0x1c;
            memset(s+0x400,9,9);
        }
    }
    slot[4]=99;
    slot[10]=4; // Start on 1-5 for underwater profiling.
    slot[12]=90;
    memset(slot+0x10,0x77,140); // Two sets of three coin bits per byte
    memset(slot+0xa0,0x13,9*31); // Both exits
    memcpy(data+0x2718,slot+0xa0,9*31);
    memset(slot+0x3ee,0xff,18); // Paid map paths
    slot[0x1bc]=0xff;
    slot[0x1bd]=1;
    slot[0x409]=1;
    data[0x1f80]=data[0x1f81]=0xff;
    for (unsigned i=0x1ffc; i<0x2718; i+=0x80) {
        memset(data+i,0xff,4);
        data[i+11]=1;
    }
    const uint32_t format[]{0x40000,1,1,1};
    auto write = [&](const char *name, const auto &bytes) {
        std::ofstream out(dir/name,std::ios::binary|std::ios::trunc);
        out.write(reinterpret_cast<const char *>(bytes),sizeof bytes);
        out.close();
        if (!out) fatal("Cannot create world test archive");
    };
    write("BigRedSave.dat",data);
    write(".nsmb2-archive-format",format);
}

extern "C" void start_guest() {
    guest = std::thread([] {
        try {
            open_dump("sdmc:/switch/nsmb2_nx/NSMB2-EUR.cxi");
            if (dump().program_id() != 0x000400000007af00ULL || dump().code().size() != 0x503000 ||
                memcmp(dump().code().data(), recomp_mem + 0x100000, 0x503000) != 0)
                fatal("Cartridge does not match the compiled European revision");
            GameImage game{"BIGRED", 0x100000, 0x602f40, 0xbeeb4, 0x4000, 0x30};
            mem::commit(game.entry, mem::page_up(game.data_end + game.bss_size) - game.entry);
            mem::commit(COURSE_BIN,0xd000);
            prepare_world_test();
            kernel::init(game);
            kernel::run(game);
        } catch (GuestStop &) {
        } catch (const std::exception &e) {
            try { fatal("Runtime error: %s", e.what()); } catch (GuestStop &) {}
        }
    });
}

void stopGraphicsWorker();
extern "C" void stop_guest() {
    if (!guest.joinable()) return;
    {
        std::lock_guard lock(kernel::k().lock);
        nx_stopping = true;
        kernel::k().timer_cv.notify_all();
        for (auto &t : kernel::k().threads) t->cv.notify_all();
    }
    guest.join();
    stopGraphicsWorker();
    auto &k = kernel::k();
    if (k.timer_thread.joinable()) k.timer_thread.join();
    for (auto &t : k.threads) if (t->host.joinable()) t->host.join();
}
