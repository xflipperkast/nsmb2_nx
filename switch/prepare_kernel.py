"""Adapt pinned Clockwork worker lifetimes to hbloader's in-process NRO unload."""
from pathlib import Path
import sys

source, dest = map(Path, sys.argv[1:])
dest.mkdir(parents=True, exist_ok=True)
for name in ("kernel.cpp", "svc.cpp"):
    code = (source / name).read_text()
    changes = {
        "std::_Exit(0);": 'fatal("Guest process exited");',
    }
    if name == "kernel.cpp":
        changes.update({
            "const auto start_time = std::chrono::steady_clock::now();":
                """const auto start_time = std::chrono::steady_clock::now();
std::atomic<int64_t> pause_ns{0};
std::atomic<int64_t> frozen_ns{-1};
std::condition_variable resume_cv;""",
            "uint64_t ticks() {": """
extern "C" void settings_pause(bool pause) {
    std::lock_guard guard(k().lock);
    auto now=std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now()-start_time).count();
    if(pause && frozen_ns<0) frozen_ns=now;
    if(!pause && frozen_ns>=0) {
        pause_ns+=now-frozen_ns.load();
        frozen_ns=-1;
        resume_cv.notify_all();
    }
    k().timer_cv.notify_all();
}
extern "C" void wait_settings(std::unique_lock<std::mutex>& lk) {
    while(frozen_ns>=0 && !nx_stopping) resume_cv.wait(lk);
}
uint64_t ticks() {""",
            "return ns_to_ticks(uint64_t(ns.count()));":
                """auto frozen=frozen_ns.load();
    return ns_to_ticks(uint64_t(std::max<int64_t>(0,(frozen<0?ns.count():frozen)-pause_ns.load())));""",
            "void timer_loop() {": "void timer_loop() { nx_timer_core();",
            "t->cv.wait(lk, [t] { return k().current == t; });":
                "t->cv.wait(lk, [t] { return nx_stopping || k().current == t; });\n"
                "    if (nx_stopping) throw GuestStop{};",
            "auto &timers = k().timers;": "if (nx_stopping) return;\n        if(frozen_ns>=0){ resume_cv.wait(lk); continue; }\n        auto &timers = k().timers;",
            "t->host = std::thread(thread_main, t);\n        t->host.detach();":
                "t->host = std::thread([t] { try { thread_main(t); } catch (GuestStop &) {} });",
            "for (;;) cur->cv.wait(lk);": "throw GuestStop{};",
            "k().timer_thread.detach();": "",
        })
    else:
        changes["uint32_t r = kernel::dispatch(lk, ctx, imm, addr);"] = (
            "wait_settings(lk); if (nx_stopping) throw GuestStop{};\n"
            "    uint32_t r = kernel::dispatch(lk, ctx, imm, addr);")
        code='#include <mutex>\nextern "C" void wait_settings(std::unique_lock<std::mutex>&);\n'+code
    for old, new in changes.items():
        if code.count(old) != 1:
            raise ValueError(f"Unexpected {name} revision at {old}")
        code = code.replace(old, new)
    (dest / name).write_text('#include "lifetime.h"\nextern "C" void nx_timer_core();\n' + code)
