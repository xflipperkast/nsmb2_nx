#include "kernel/kernel.h"
#include "game_code.h"
#include "memory.h"
#include "log.h"
#include "lifetime.h"
#include "dump.h"
#include "platform.h"
#include <atomic>
#include <bitset>
#include <cstdarg>
#include <cstring>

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
std::filesystem::path state_dir() { return "sdmc:/switch/nsmb2_nx/userdata"; }
std::filesystem::path game_dir(uint64_t id) { return state_dir() / std::to_string(id); }
uint64_t console_id() { return 0x4e534d42324e5801ULL; }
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
            kernel::init(game);
            kernel::run(game);
        } catch (GuestStop &) {
        } catch (const std::exception &e) {
            try { fatal("Runtime error: %s", e.what()); } catch (GuestStop &) {}
        }
    });
}

extern "C" void stop_guest() {
    if (!guest.joinable()) return;
    {
        std::lock_guard lock(kernel::k().lock);
        nx_stopping = true;
        kernel::k().timer_cv.notify_all();
        for (auto &t : kernel::k().threads) t->cv.notify_all();
    }
    guest.join();
    auto &k = kernel::k();
    if (k.timer_thread.joinable()) k.timer_thread.join();
    for (auto &t : k.threads) if (t->host.joinable()) t->host.join();
}
