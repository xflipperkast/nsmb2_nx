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
            "void timer_loop() {": "void timer_loop() { nx_timer_core();",
            "t->cv.wait(lk, [t] { return k().current == t; });":
                "t->cv.wait(lk, [t] { return nx_stopping || k().current == t; });\n"
                "    if (nx_stopping) throw GuestStop{};",
            "auto &timers = k().timers;": "if (nx_stopping) return;\n        auto &timers = k().timers;",
            "t->host = std::thread(thread_main, t);\n        t->host.detach();":
                "t->host = std::thread([t] { try { thread_main(t); } catch (GuestStop &) {} });",
            "for (;;) cur->cv.wait(lk);": "throw GuestStop{};",
            "k().timer_thread.detach();": "",
        })
    else:
        changes["uint32_t r = kernel::dispatch(lk, ctx, imm, addr);"] = (
            "if (nx_stopping) throw GuestStop{};\n"
            "    uint32_t r = kernel::dispatch(lk, ctx, imm, addr);")
    for old, new in changes.items():
        if code.count(old) != 1:
            raise ValueError(f"Unexpected {name} revision at {old}")
        code = code.replace(old, new)
    (dest / name).write_text('#include "lifetime.h"\nextern "C" void nx_timer_core();\n' + code)
