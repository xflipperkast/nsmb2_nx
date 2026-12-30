"""Adapt the software renderer and track buffer flips separately from VBlank."""
from pathlib import Path
import sys

src, out = map(Path, sys.argv[1:])
raster = (src / "video/raster.cpp").read_text()
changes = {
    "unsigned hw = std::thread::hardware_concurrency();": "unsigned hw = 4; // caller and two workers",
    "for (auto &w : workers) w.detach();": """}
    bool stopping = false;
    ~Pool() {
        {
            std::lock_guard lk(lock);
            stopping = true;
            wake.notify_all();
        }
        for (auto &w : workers) w.join();""",
    "void work(int lane) {": "void work(int lane) {\n        nx_pin_worker(lane);",
    "return generation != seen; });": "return stopping || generation != seen; });\n                if (stopping) return;",
}
for old, new in changes.items():
    if raster.count(old) != 1:
        raise ValueError(f"Unexpected rasterizer at {old}")
    raster = raster.replace(old, new)
(out / "raster.cpp").write_text('extern "C" void nx_pin_worker(int);\n' + raster)

gsp = (src / "hle/gsp.cpp").read_text()
at = "lcd[screen] = {info[1], info[3], info[4]};"
if gsp.count(at) != 1:
    raise ValueError("Unexpected GSP implementation")
(out / "gsp.cpp").write_text('extern "C" void nx_flip();\n' + gsp.replace(at,
    "if (!screen && info[1] && info[1] != lcd[screen].addr) nx_flip();\n        " + at))
