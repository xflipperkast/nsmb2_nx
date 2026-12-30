# Experimental Switch build

The European release (CTR-P-ABEP) runs as a native AArch64 homebrew application. Clockwork translates the game's ARM and Thumb code to C ahead of time. Its runtime handles 3DS services and graphics commands. This build is still too slow for normal play.

## Install and run

Copy the contents of `dist/switch/nsmb2_nx/` to `sdmc:/switch/nsmb2_nx/`. Keep any existing `userdata/` directory. The four required files are `nsmb2.nro`, `NSMB2-EUR.cxi`, `mii.romfs` and `shared-font.bcfnt`. Keep the package private because the executable also contains game code.

Hold R while starting a game to open hbmenu in application mode. Launch **NSMB2 deko3d**. Use application mode for the larger memory budget. First-run prompts can take several seconds to respond. Choose Cancel on the SpotPass activation prompt for offline play.

- Use the left stick for the circle pad. The D-pad, face buttons and L/R map directly. Plus and Minus map to Start and Select.
- The enlarged upper screen is on the left. Touch the smaller screen on the right for 3DS touchscreen input.
- Hold ZL and ZR together to exit. Avoid exiting while the game is saving.

## Rebuild

From the repository root, follow the Windows prerequisites in [BUILD.md](../BUILD.md). Use Python 3.12 and a local decrypted European cartridge image. Prepare the runtime, game code and system resources in PowerShell.

```powershell
.\scripts\prepare.ps1 -Cartridge 'C:\path\to\game.3ds'
```

In Ubuntu under WSL, install GNU Make 4.3 or later, Python 3.11 or later and devkitPro with devkitA64, libnx, deko3d, uam, nacptool and elf2nro. The Makefile defaults to `/opt/devkitpro`. From PowerShell in the same repository run

```powershell
wsl.exe -d Ubuntu -- bash -lc 'make -j8 -f switch/Makefile OUT=~/build/nsmb2-native package'
```

The build checks the code image hash, compiles the vertex, fragment and compute shaders, embeds them and the code image in the NRO and verifies the CXI before packaging. Use an empty OUT directory for a clean build.

## Native vertex programs

`native_shader.py` reads the DVLB libraries in the local executable and CXI. It resolves shader calls, branch targets, and return addresses ahead of time. GCC specializes Clockwork's arithmetic for each instruction and swizzle. The 12 libraries in the European release supply 22 entry points. The resulting C++ stays in the build directory.

At draw time the backend checks the uploaded instructions, swizzle table and entry point. A match runs native AArch64 code with the current uniforms. Other programs use the NEON interpreter and vertex cache. Both paths run on the CPU. Native batches with at least 512 input references and 256 unique vertices use the calling thread and two workers. The workers read the latched uniforms and write disjoint output slices. Assembly starts after all slices complete. The guest shuts down before the worker threads are joined.

Run the following checks from the repository root in Ubuntu with g++ installed.

```sh
make -f switch/Makefile OUT=~/build/nsmb2-native test-shaders
python3 switch/test_tiles.py
```

The shader test compares 512 randomized inputs per entry point against the unmodified interpreter on the host. The second test checks UI combiner selection, packed 24-bit writes, tile relocation and invalidation, 16-bit transfers with different source and destination widths, and conversion to RGB8.

## Native color programs

The file `switch/tev.txt` lists 75 observed combiner signatures. Each row has four hexadecimal words per stage for the three source operands and the operation. Colors remain dynamic. The build emits one fragment shader per signature and packs all 75 into `tev.bin`. The renderer binds a new shader only when the signature changes. The CPU checks all instruction words after the signature lookup. Unknown combinations retain the general combiner path. The `direct` and `generic` counters cover draws using native texture samplers.

The optional test `python3 switch/test_tev.py` requires ModernGL and an OpenGL 4.3 context. It compares 256 randomized inputs per signature with the existing combiner shader. The host tile test also checks selection and rejection of mutated signatures.

## Renderer and measurements

The Switch backend groups consecutive draws with compatible targets. For color surfaces up to 1024×1024 and batches of up to 1024 draws, it uses deko3d's graphics pipeline. The CPU runs the compiled PICA programs, tests the clip planes and prepares lighting. For fully inside triangles on the native path the native vertex shader performs perspective division, viewport and depth transforms, subpixel rounding and varying setup. Partially clipped primitives retain the CPU projection path. Oversized packets can reconstruct CPU triangles from the queued clip-space data. The GPU fetches vertex data, rasterizes triangles, interpolates attributes, shades fragments and handles depth, stencil and blending. A compute shader decodes the game's tiled textures into a 64 MiB pool of pitch-linear RGBA8 images. Native deko3d samplers handle filtering, borders and wrap modes. A lookup uses sampled words as a hint and checks the full source bytes, dimensions and format before reusing a texture. If a batch exceeds the pool or has unsupported dimensions, the fragment shader samples the original storage buffer for that batch. Hardware filtering can round colors slightly differently from the software sampler.

The CPU computes a clip mask once per vertex of each primitive. Hardware packets use 53 words per lit triangle and 47 per unlit triangle, plus four index and coordinate words. The draw stores a single viewport shared by all projected triangles. Only the compute path builds edge equations. A 128-entry cache compares the reciprocal W, normal quaternion and view vector bit-for-bit before reusing a lighting result. Its validity bits reset at each draw so a new light or LUT state cannot reuse an old result. The renderer swaps submitted packet storage into the batch cache once the GPU has its own copy.

The renderer normalizes the render-target IDs for RGB565 and RGB5A1 before transferring to the LCD. This fixes the purple cast on the top screen. The host regression test checks all five color formats.

Compute passes import and export guest surfaces using native RGBA8 and Z24S8 targets. Uniform planes use hardware clears after a complete byte comparison. The renderer skips import when every attached plane is uniform. A depth attachment can stay bound through color-only overlays, with depth and stencil disabled for those draws. A batch that starts with depth keeps its original attachment boundaries for static pass reuse. The renderer submits a fence and lets the CPU continue after a draw. It resolves pending color and depth writes on overlapping surface or texture reads, before reusing the packet buffer, on software fallback, or at command-list completion before signaling P3D. Only one packet can be in flight. Data still returns to guest memory at these boundaries. The backend can reuse a byte-identical batch. Larger batches and depth-only draws use the 8×8 compute rasterizer with tile caching. Unsupported states can fall back to CPU rasterization.

The application appends five-second samples to `sdmc:/switch/nsmb2_nx/fps.log`. Top flips count changes in the upper LCD buffer address. They measure game updates independently of display refresh and can miss in-place updates. The triangle counters cover rasterization only. Timings overlap, including vertex processing within command processing.

The `native` and `fallback` fields count vertex calls by path. The `graphics` and `compute` counters separate hardware rasterization from compute rasterization. GPU timestamps give elapsed time in `gpu_ms`. The `wait` field measures CPU time blocked on the fence. GPU time can overlap CPU work. Earlier builds included submission in the wait measurement. Counters are sampled separately, so a batch can straddle two samples.

The `projected` counter counts vertices packed for GPU projection, including packets later reused from the cache. The `pipelined` counter counts packets reaching the next submission with a previous draw pending. It excludes draws resolved by an earlier dependency or a list boundary. The `sampled` counter tracks draws submitted with native samplers. The `decoded` counter tracks texture cache misses. To compare steady scenes, save the log locally and run `python3 switch/profile_fps.py fps.log`. Use `--start` and `--end` to select inclusive line numbers. Each row shows milliseconds per top flip. The remaining time under `other` is elapsed time minus wait and vertex work. It includes game logic, staging and pacing. The `nonwait ms` column is wall time excluding the measured GPU fence wait. It includes game logic, scheduling and other stalls, so it is only an estimate of CPU-side frame cost. The `light reuse` column divides `light_hits` by `light_total` for hardware packets, including packets subsequently reused in full. Compare several consecutive samples because counters can straddle sample boundaries.

## Switch measurements

The following ranges are upper-screen buffer changes per second, measured in five-second samples on the same Switch. The target is 60. These short samples do not cover the whole game.

| Scene | Compute rasterizer | Graphics with shader filtering | Graphics with native samplers |
| --- | ---: | ---: | ---: |
| Title menu | 7.8–8.2 | 10.4–10.8 | 13.6 |
| World 1 map near 1-1 | ~3.8 | 5.2–5.4 | 6.0–6.4 |
| World 1-1 near the castle | 6.8–7.0 | 10.2–11.2 | 14.2–15.2 |

Near the castle, GPU time fell from about 68 ms per update to 40–43 ms after warm-up. CPU vertex processing took about 7.6 ms. On the map, CPU vertex processing alone took about 56–58 ms. The opening cinematic also has CPU-bound scenes. Synchronous batch readback and CPU-side vertex work still limit performance. The developer package includes local captures and the logs `dist/diagnostics/fps-graphics.log` and `dist/diagnostics/fps-samplers.log`.

The projection and fence build measured 13.8 to 14.0 on the title, about 6.2 on the map and 15.8 to 16.0 near the castle. In `dist/diagnostics/fps-project.log` samples 71 through 74, GPU time was 39 to 40 ms per update and blocked CPU time was 38 to 39 ms. All 74 samples recorded zero packets reaching a new submission with a prior packet outstanding. The new path can overlap CPU packet preparation and cache copies, but the measured scenes still require frequent synchronization. The earlier read timer included the input cache copy, which now runs after submission outside that timer.

The build with specialized color programs and parallel native vertex shading measured 14.8 to 15.4 top flips per second on the title, 8.8 to 9.2 on the map and 19.0 to 19.2 near the castle after warm-up. Samples 58 through 62 in `dist/diagnostics/fps-tev.log` show about 30 ms of GPU work, 29 ms of CPU wait, 6 ms of vertex processing and 17 ms of other elapsed time per update. The GPU and wait measurements overlap. This remains short of the 16.7 ms budget for 60 updates per second. Recompiling the same GLSL with uam produced a one-byte variation in SAMPLERS.dksh. The packaged NRO matches the one tested on the Switch.

## CPU optimization results

In `dist/diagnostics/fps-cpu.log`, the title reached 15.6 to 15.8 upper-screen changes per second. Near the 1-1 node the map reached 9.8 to 10.0. Time outside the GPU wait fell from roughly 76 to 64 ms per map update. Vertex processing stayed near 41 ms while lighting reuse reached 65%. The changes were measured together, so the timings do not establish an independent speedup from four-lane shader arithmetic.

Sample 57 measured 19.4 near the start of 1-1. Samples 58 through 62 recorded 16.4 to 17.8 during active play, with 30 to 34 ms of GPU work and 24 to 26 ms outside the fence wait per update. These moving samples cover a different workload from earlier stationary tests. Some draws use the general color interpreter farther into the level. All 62 samples recorded zero CPU-rasterized triangles and zero interpreted vertex calls. The game still uses CPU work for native vertex programs, clipping and lighting.

## Terrain and model tests

The hardware run in `dist/diagnostics/fps-direct.log` measures upper-screen buffer changes over five seconds per sample. GPU timestamps divide the work into import and setup (`pre_ms`), graphics (`draw_ms`) and export (`export_ms`). The GPU and CPU fence wait overlap.

| Scene | Samples | Updates/s | Vertex ms/update | GPU ms/update |
| --- | --- | --- | --- | --- |
| Title | 7?10 | 17.6?18.0 | 21.7?22.0 | 16.4?17.1 |
| Flight | 18?20 | 39.8?40.4 | 10.9?12.1 | 3.4 |
| Busy ground scene | 25?32 | 13.0?13.2 | 40.9?41.5 | 7.8?8.1 |
| World 1 map | 42?48 | 11.0?11.4 | 36?40 | 29?30 |
| Start of 1-1 | 52?57 | 22.2 | 5.6?5.8 | 24.1?24.6 |
| Movement near the first blocks | 58?59 | 19.8?21.0 | 6.3?7.4 | 24.4?27.0 |

The mesh cache checks the native function, input and output mapping, uniform state and ordered input attribute bytes. It stores transformed vertices for large draws with 64 to 2048 unique vertices. The `vertex_reuse` counter counts skipped native shader calls. The busy ground sequence reused completed packets but showed no mesh hits in samples 25?32. The CPU still prepared both packets. On the map, sample 43 reused 41,510 vertices and ran 1,554,562 native calls with zero new texture decodes. At the castle the fence wait alone exceeded the 16.7 ms frame budget. All 59 samples used hardware rasterization and native vertex programs.

## CPU vertex changes

The native vertex programs use ordinary multiplication first. The Switch checks the thread's floating-point invalid-operation flag around each call. If raised, it clears the output and replays the vertex with PICA multiplication rules, including zero times infinity. The host test also exercises retries with the flag already set. All generated native calls require zero-initialized output registers.

The mesh cache hashes the complete input key, including packed attributes. It checks full equality before returning a hit. Indexed native draws enter the unique-vertex path at 96 indices and other draws at 512. Native programs write directly into the selected cache slot. Complete triangle lists use references to that storage, preserving partial lists across draws. The normal viewport rejects outside triangles and queues fully inside triangles before copying into the polygon clipper.

The packaged NRO matches the tested copy on the Switch. A second build produced the same ELF but differed by eight bytes in compiled fragment shaders.

Audio output is muted. Multiplayer is unsupported. Lighting is approximate and some transitions may show banding. Setup prompts repeated on restart and the file menu showed no saved 1-1 clear. Do not rely on progress persisting after exiting.
