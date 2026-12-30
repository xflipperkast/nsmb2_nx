# Experimental Switch build

The European release (CTR-P-ABEP) runs as a native AArch64 homebrew application. Clockwork translates the game's ARM and Thumb code to C ahead of time. Its runtime handles 3DS services and graphics commands. The current build averages about 55 top-screen updates per second on the stationary 1-1 map and 47 in the tested part of 1-1.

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

`native_shader.py` reads the DVLB libraries in the local executable and CXI. It resolves shader calls, branch targets, and return addresses ahead of time. The generator decodes arithmetic operands, source swizzles and destination masks ahead of time. It emits named scalar temporaries so the AArch64 compiler can remove dead components and keep intermediate values in registers. A masked instruction reads all operands before writing its destination, including when a source and destination overlap. Dot products keep their original order with contraction disabled. The 12 libraries in the European release supply 22 entry points. The resulting C++ stays in the build directory.

At draw time the backend checks the uploaded instructions, swizzle table and entry point. Eligible indexed model draws run on the GPU. Remaining matches run native AArch64 code with the current uniforms. Other programs use the NEON interpreter and vertex cache. Native batches on a cache miss with 256 or more unique vertices and either indexed input or at least 512 references use the calling thread and two workers. The workers read the latched uniforms and write disjoint output slices. Assembly starts after all slices complete. The guest shuts down before the worker threads are joined.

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

The Switch backend groups consecutive draws with compatible targets. For color surfaces up to 1024×1024 and batches of up to 1024 draws, it uses deko3d's graphics pipeline. The CPU runs the remaining compiled PICA programs and tests clip planes for draws outside the indexed model path. A separate deko3d vertex shader evaluates supported lighting modes. For fully inside triangles on the native path the native vertex shader performs perspective division, viewport and depth transforms, subpixel rounding and varying setup. Partially clipped primitives retain the CPU projection path. Oversized packets can reconstruct CPU triangles from the queued clip-space data. The GPU fetches vertex data, rasterizes triangles, interpolates attributes, shades fragments and handles depth, stencil and blending. A compute shader decodes the game's tiled textures into a 64 MiB pool of pitch-linear RGBA8 images. Native deko3d samplers handle filtering, borders and wrap modes. A lookup uses sampled words as a hint and checks the full source bytes, dimensions and format before reusing a texture. If a batch exceeds the pool or has unsupported dimensions, the fragment shader samples the original storage buffer for that batch. Hardware filtering can round colors slightly differently from the software sampler.

For CPU-transformed batches, the CPU computes a clip mask once per vertex. Hardware packets use 69 words per GPU-lit triangle, 54 for CPU-lit triangles and 48 for unlit triangles, plus three indices each. The draw stores a single viewport shared by all projected triangles. Only the compute path builds edge equations. For CPU lighting, a 128-entry cache compares the reciprocal W, normal quaternion and view vector bit-for-bit before reusing a lighting result. Its validity bits reset at each draw so a new light or LUT state cannot reuse an old result. The renderer swaps submitted packet storage into the batch cache once the GPU has its own copy.

The renderer normalizes the render-target IDs for RGB565 and RGB5A1 before transferring to the LCD. This fixes the purple cast on the top screen. The host regression test checks all five color formats.

The general conversion path uses RGBA8 and Z24S8. The 16-bit path is described below. Uniform planes use hardware clears after a complete byte comparison. The renderer skips import when every attached plane is uniform. A depth attachment can stay bound through color-only overlays, with depth and stencil disabled for those draws. An incompatible depth attachment starts another batch. The renderer submits a fence and lets the CPU continue after a draw. It resolves pending color and depth writes on overlapping surface or texture reads, before reusing the packet buffer, on software fallback, or at command-list completion before signaling P3D. Only one packet can be in flight. Data still returns to guest memory at these boundaries. The backend can reuse a byte-identical batch. Larger batches and depth-only draws use the 8×8 compute rasterizer with tile caching. Unsupported states can fall back to CPU rasterization.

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
| Title | 7 to 10 | 17.6 to 18.0 | 21.7 to 22.0 | 16.4 to 17.1 |
| Flight | 18 to 20 | 39.8 to 40.4 | 10.9 to 12.1 | 3.4 |
| Busy ground scene | 25 to 32 | 13.0 to 13.2 | 40.9 to 41.5 | 7.8 to 8.1 |
| World 1 map | 42 to 48 | 11.0 to 11.4 | 36 to 40 | 29 to 30 |
| Start of 1-1 | 52 to 57 | 22.2 | 5.6 to 5.8 | 24.1 to 24.6 |
| Movement near the first blocks | 58 to 59 | 19.8 to 21.0 | 6.3 to 7.4 | 24.4 to 27.0 |

That build checked the native function, input and output mapping, full uniform state and ordered input attribute bytes for draws with 64 to 2048 unique vertices. The `vertex_reuse` counter counts skipped native shader calls. The busy ground sequence reused completed packets but showed no mesh hits in samples 25 to 32. The CPU still prepared both packets. On the map, sample 43 reused 41,510 vertices and ran 1,554,562 native calls with zero new texture decodes. At the castle the fence wait alone exceeded the 16.7 ms frame budget. All 59 samples used hardware rasterization and native vertex programs.

## CPU vertex changes

The native vertex programs use ordinary multiplication first. The Switch checks the thread's floating-point invalid-operation flag around each call. If raised, it clears the output and replays the vertex with PICA multiplication rules, including zero times infinity. The host test also exercises retries with the flag already set. All generated native calls require zero-initialized output registers.

The initial mesh cache hashed the complete input key, including packed attributes. It checks full equality before returning a hit. Indexed native draws enter the unique-vertex path at 96 indices and other draws at 512. Native programs write directly into the selected cache slot. Complete triangle lists use references to that storage, preserving partial lists across draws. The normal viewport rejects outside triangles and queues fully inside triangles before copying into the polygon clipper.

In `dist/diagnostics/fps-vertex.log`, the title (samples 8 to 9) reached 19.4 to 20.0 upper-screen changes per second. Samples 18 to 19 reached 41.6 in flight. Samples 25 to 30 recorded 13.8 to 14.0 on the busy ground sequence with 35.9 to 36.9 ms of vertex processing. Samples 41 to 47 recorded 11.6 to 11.8 on the map with 32.6 to 34.5 ms of vertex processing. Ground samples had no mesh hits. Map sample 42 reused 52,190 vertices and ran 1,616,438 native calls. These are combined changes and the individual contributions are unknown.

The packaged NRO matches the tested copy on the Switch. A second build produced the same ELF but differed by eight bytes in compiled fragment shaders.

## Parallel lighting and packet generation

The [reference project's settings](https://github.com/starboard-nx/nsmb2-switch/tree/main/kit/config-defaults) suggested trying graphics workers and earlier submission. This implementation uses the same three CPU lanes as the vertex programs. The submitting lane reserves all offsets before the workers start. Each job processes up to 128 consecutive triangles from a single draw and owns its lighting cache. Packets below 384 triangles stay on one lane. Workers write disjoint ranges directly into the final packet, preserving primitive order. The host test compares serial and parallel bytes for lit and unlit triangles with both projection paths.

When the color target changes, the renderer submits the preceding group before shading vertices for the new target. Reads of overlapping guest buffers still resolve pending writes. The existing `pipelined` counter only counts arrivals at dispatch with an outstanding job. A dependency may resolve that job earlier. A zero count provides no evidence of overlap. The changes were measured together.

Compare `dist/diagnostics/fps-vertex.log` and `dist/diagnostics/fps-workers.log`. Samples 25 to 30 in both logs averaged 13.87 and 16.06 upper-screen changes per second on the busy ground sequence. The raster timer fell from 29.36 to 20.50 ms per change while the GPU stayed near 8 ms. The stationary map averaged 11.75 and 12.25 changes per second (prior samples 41 to 44 and new samples 40 to 43). Samples 49 to 52 near the castle stayed around 22.3. The next two samples during movement measured 21.6 and 20.8. The level still spent roughly 25 ms waiting for GPU completion.

## Native model reuse and clipping

Each generated AArch64 shader records the floating-point registers it reads, including dynamically indexed bone matrices. Each worker writes its own 128-byte row. The renderer combines the rows after all workers return. Both paths of a retried vertex contribute to the record. Only registers read on the cached execution need to match because a branch or indirect lookup must read its inputs before it can change which registers it uses. Boolean and integer uniforms, the native program, mappings, and packed vertex attributes must still match exactly. A hash only filters candidates.

The cache keeps up to 256 transformed draws with 32 to 16,384 unique vertices each and at most 131,072 live vertices overall. The `mesh_miss` counter measures vertices transformed on a cache miss. The `small` counter covers vertices from the short draw path. Cached vertices retain their seven clip bits. On the standard viewport each list, strip or fan can reject fully outside primitives before assembling them, queue inside primitives directly and pass partial intersections through the polygon clipper. A continued strip or fan uses the original assembler.

The table compares the prior `fps-workers.log` run with `fps-mesh.log` on the Switch. Samples refer to five-second intervals. The vertex timer includes shading and primitive assembly.

| Scene | Previous samples | New samples | Vertex ms before / after | Upper-screen changes per second before / after |
| --- | --- | --- | --- | --- |
| Title | 8 to 12 | 8 to 12 | 15.30 / 9.68 | 19.59 / 22.59 |
| Busy ground sequence | 25 to 29 | 24 to 28 | 35.34 / 29.60 | 16.08 / 17.60 |
| Stationary map | 40 to 43 | 37 to 40 | 33.46 / 16.97 | 12.25 / 15.35 |
| Start of 1-1 | 49 to 51 | 47 to 49 | 5.38 / 4.63 | 22.33 / 22.80 |

Native vertex calls per map update fell from 27,608 to 6,689. The GPU wait remained near 30 ms. Moving samples 52 and 53 reached 20.4 and 19.6 changes per second. The camera moved farther than in the prior test, so the two moving runs cover different geometry. The test NRO matched the copy read back from hardware. The separate verification build matched the ELF with the same eight bytes of shader package differences observed previously.

## Sampler uploads and fragment inputs

For sampler draws, only newly decoded images need their compressed texture data on the GPU. The CPU still checks the full bytes and holds an exact packet for reuse. Uploads skip cached texture ranges of at least 1 KiB after collecting all decode inputs. A failed sampler setup restores the full upload path. The `skipped_MB` counter reports omitted texture copies. The packet size counter `MB` still includes them.

The vertex shader passes the initial combiner color and packed flags to specialized fragment programs without interpolation. The lower ten bits of the original state word still select the stage count and UI mode. Consecutive draws reuse matching sampler, blend, write mask, depth, stencil and scissor bindings. Draw order stays unchanged.

Run `python3 switch/test_draw_flags.py OUT` with ModernGL, substituting the build directory containing `SAMPLERS.glsl` and the generated `tev*.frag` files. It compares color and depth against the general sampler path across 1,024 random states per program.

## Incremental texture decoding

A guest address identifies a candidate for updating a decoded image. Reuse requires the same dimensions, format and source size. The previous packet must have completed and no draw in the current packet may reference that slot. The decoder compares the full Morton-ordered bytes of each 8 by 8 tile before skipping it. `decode_tiles` and `unchanged_tiles` count dispatched and skipped tiles on image misses. A complete image hit increments neither. Uncompressed formats now fetch directly from the tile offset. ETC and ETC1A4 retain their block decoder.

The optional ModernGL test `python3 switch/test_decode.py` compares the fast path against the original texture reader for all 14 formats and 28,672 pixels. The C++ tests also change individual bytes in the first, interior and final tiles to check update positions and Y inversion.

## Switch results for the texture changes

Compare `dist/diagnostics/fps-mesh.log` and `dist/diagnostics/fps-delta.log` at the same sample numbers. The intermediate `fps-flat.log` build included upload and shader changes without incremental decoding.

| Scene | Samples | Previous updates/s | New updates/s | Previous GPU ms | New GPU ms |
| --- | --- | --- | --- | --- | --- |
| Title | 8 to 12 | 22.59 | 23.11 | 16.76 | 16.57 |
| Busy ground sequence | 24 to 28 | 17.60 | 17.55 | 7.92 | 7.81 |
| Stationary map | 37 to 40 | 15.35 | 15.25 | 29.26 | 29.21 |
| Start of 1-1 | 47 to 51 | 22.67 | 25.68 | 24.03 | 18.98 |

The intermediate build reached 23.07 at the castle. In the final build GPU setup time there averaged 2.22 ms per update, down from 6.27 ms. Sample 49 dispatched 2,334 tile decodes and left 1,554,162 tiles unchanged. Samples 52 and 54 included jumps and measured 25.0 and 24.4 updates per second. Samples 55 and 56 include the pause menu. The short jumps do not establish a sustained rate for a full course. The map and cinematic did not show a meaningful gain. The map spent 23.76 ms per update in GPU draws and the cinematic spent 30.15 ms processing vertices.

The distributed NRO matched the hardware download by SHA-256. A second build produced the same ELF. The packaged shaders differed in eight bytes across SAMPLERS.dksh and tev.bin.

## Indexed draws and CPU vertex inputs

Each CPU worker maps attributes to input registers once per range. Fixed inputs and default components stay in place between vertices. The host test compares all four source types and all component counts against the original loader, including duplicate register assignments.

The deko3d path uses 32-bit indices. Each index encodes a triangle payload word offset and a two-bit corner number. Within each 128-triangle packing job, the renderer reuses an earlier raw corner only after comparing all 15 input floats, plus seven lighting inputs when enabled. Clipped corners retain their own coordinates. The index_reuse counter counts skipped corner writes and excludes them from the lighting lookup counters.

Compare the same sample numbers in fps-delta.log and fps-index.log in dist/diagnostics. These are five-second upper-screen update rates from one Switch run per build.

| Scene | Samples | Previous updates/s | Indexed updates/s | Previous CPU vertex ms | Indexed CPU vertex ms |
| --- | --- | --- | --- | --- | --- |
| Title | 8 to 12 | 23.11 | 23.34 | 9.27 | 8.73 |
| Busy ground sequence | 24 to 28 | 17.55 | 18.51 | 30.15 | 27.26 |
| Stationary map | 37 to 40 | 15.25 | 15.29 | 17.22 | 17.02 |
| Start of 1-1 | 47 to 51 | 25.68 | 25.83 | 4.90 | 4.64 |

Only the ground sequence shows a clear improvement. GPU draw time on the map averaged 24.05 ms. The two changes were measured together, so the results do not isolate their individual effects.

## Shorter fragment programs

Each of the 75 known combiner signatures has two programs. The second half of tev.bin omits fog and exclusion clipping. The vertex shader passes up to six packed material colors without interpolation, removing fragment storage reads in that path. Rectangle inclusion still uses the hardware scissor. The compact counter counts draws using a shorter program and is included in direct. The general sampler path still handles unknown signatures.

Compare dist/diagnostics/fps-index.log and fps-compact.log. Each row uses stationary or matching cinematic samples from one hardware run per build. Rates count upper-screen updates. Draw times exclude import and export.

| Scene | Previous samples | New samples | Previous updates/s | New updates/s | Previous GPU draw ms | New GPU draw ms |
| --- | --- | --- | --- | --- | --- | --- |
| Title | 8 to 12 | 8 to 12 | 23.34 | 23.80 | 12.94 | 12.42 |
| Busy ground sequence | 24 to 28 | 25 to 29 | 18.51 | 18.55 | 6.79 | 6.33 |
| Stationary map | 37 to 40 | 38 to 41 | 15.29 | 15.55 | 24.05 | 23.54 |
| Start of 1-1 | 47 to 51 | 50 to 54 | 25.83 | 26.43 | 13.74 | 13.11 |

GPU drawing improved in all four samples. Ground CPU vertex time remained high at 27.58 ms. On the map, the GPU took 28.49 ms including setup and export. The 1-1 measurements cover the castle area only. A second build produced the same ELF with 15 differing bytes in the compiled tev.bin bundle.

## Direct ARM64 vertex arithmetic

The largest fast vertex function in the Switch ELF dropped from 26,708 to 13,728 bytes. This build retains the original mesh cache. The intermediate fps-chain.log experiment with a larger indexed cache is excluded. Compare dist/diagnostics/fps-compact.log with fps-direct.log. The title comparison stops before direct sample 11, where the accumulated timers covered roughly twice the reported interval.

| Scene | Previous samples | Direct samples | Previous updates/s | Direct updates/s | Previous vertex ms | Direct vertex ms |
| --- | --- | --- | --- | --- | --- | --- |
| Title | 8 to 10 | 8 to 10 | 24.13 | 24.32 | 8.20 | 6.58 |
| Busy ground sequence | 25 to 29 | 24 to 28 | 18.55 | 20.28 | 27.58 | 23.39 |
| Stationary map | 38 to 41 | 36 to 39 | 15.55 | 15.95 | 16.47 | 15.03 |
| Start of 1-1 | 50 to 54 | 47 to 51 | 26.43 | 26.87 | 4.60 | 4.07 |

The ground sequence averaged 25,330 native vertex calls per update before and 25,309 after. The lookup_ms and shade_ms timers are subsets of vertex time. On the ground they averaged 2.71 ms for matching and 13.43 ms for batch buffer setup, input loading, shader execution, output mapping and clip masks. The remaining vertex time includes index collection, primitive assembly and the small draw path. GPU time on the map averaged 28.55 ms.

## Model shader decompilation

Run `python3 switch/decompile_model.py` from the repository root with the local European CXI and switch/tev.txt present. The tool writes instruction-addressed pseudocode for 19 model shader routines to build/decompiled/model.pseudo. The material listing in build/decompiled/materials.pseudo reconstructs 75 combiner configurations from observed render state. These are rendering routines and expressions. They do not reconstruct level logic or the original C++ source.

The temporary Switch probe counted CPU vertex calls and submitted GPU triangles by program. In fps-probe.log sample 25, entry 427 with flags 0xa683 accounted for 68% of recorded calls. It blends positions and normals using the bone palette and calculates two texture coordinates. In map sample 36, entry 433 with flags 0x8285 accounted for 78%. It uses a rigid transform and one texture coordinate. The shader generator specializes nine observed flag combinations at compile time. Other flags use dynamic branches. Shader selection checks the uploaded instructions and descriptors before matching the entry point and flags.

Compact material 113 covered 59% of submitted triangles in map sample 36. Materials 105 and 106 covered 78% and 61% in ground sample 25 and castle sample 45 respectively. These counts measure triangle volume, not time. The three compact programs combine only the live color channels. Multiplication keeps the original integer truncation at each stage. The optional --lit argument to test_draw_flags.py checks these three materials against the general sampler and verifies the division identity over all 65,026 possible product values.

Compare five-second samples in dist/diagnostics/fps-direct.log and fps-model.log. The build combines the vertex and material changes. Each scene is from one hardware run per build.

| Scene | Previous samples | New samples | Previous updates/s | New updates/s | Previous GPU draw ms | New GPU draw ms |
| --- | --- | --- | --- | --- | --- | --- |
| Title | 8 to 10 | 8 to 10 | 24.32 | 24.25 | 12.42 | 12.43 |
| Ground sequence | 24 to 28 | 24 to 28 | 20.28 | 21.04 | 6.39 | 5.13 |
| Stationary map | 36 to 39 | 35 to 38 | 15.95 | 19.85 | 23.52 | 12.74 |
| Start of 1-1 | 47 to 51 | 45 to 49 | 26.87 | 26.79 | 13.11 | 13.03 |

## Compact shader arithmetic and sparse texture uploads

All compact shaders use a multiply and shift for division by 255 when operands are bounded to 8-bit channels. A sum of a product and an integer uses division on the product first. A weighted blend divides only after summing the products. This retains the PICA stage rounding. Use --compact with test_draw_flags.py to compare all 75 compact shaders with the general sampler. The original TEV expression generator remains the reference for decompilation.

On sparse updates, the texture decoder now requests only the changed Morton tiles for staging. The upload merges overlapping intervals for shared sources and retains full copies for dense changes, small textures and sampler fallback. The host packet still contains complete input bytes. Compare fps-model.log and fps-range.log for this step. The two changes were measured together.

| Scene | Previous samples | New samples | Previous updates/s | New updates/s | Previous GPU draw ms | New GPU draw ms |
| --- | --- | --- | --- | --- | --- | --- |
| Title | 8 to 10 | 8 to 10 | 24.25 | 30.77 | 12.43 | 2.54 |
| Ground sequence | 24 to 28 | 22 to 25 | 21.04 | 23.14 | 5.13 | 1.66 |
| Stationary map | 35 to 38 | 32 to 35 | 19.85 | 23.14 | 12.74 | 4.65 |
| Start of 1-1 | 45 to 49 | 42 to 46 | 26.79 | 36.51 | 13.03 | 2.93 |

At the castle, GPU processing including import and export fell from 18.02 to 7.59 ms. The upload timer fell from 5.01 to 4.78 ms. CPU vertex time rose from 4.13 to 4.54 ms. Ground vertex time remained high at 21.60 ms. These are brief scene measurements, not sustained full-level results. The packaged NRO matched the hardware download. A second build produced the same ELF with 12 differing bytes in the compiled tev.bin bundle.

## Native model vertex processing

The hand-written translation in switch/skin.inc follows the program counters in build/decompiled/model.pseudo. Regenerate that listing with py switch/decompile_model.py. The generator verifies the local instruction and operand tables. Entry 427 handles two texture coordinates and entry 433 handles one. The selected modes transform position and normal with one rigid bone or two to three weighted bones, correct the stereo offset, project into clip space and generate a lighting quaternion.

Each draw prepares matrix columns once before dispatch. The Switch build emits four-lane ARM NEON arithmetic for the transforms with multiply-add contraction disabled. Unsupported modes and invalid palette indices retain the generated shader. The skin counter measures vertices submitted to eligible batches, including any per-vertex retries.

switch/vertex_feed.inc reads common packed model fields at fixed widths. switch/model_output.inc validates the semantic layout once and writes matching output groups directly into Vertex. Other layouts keep the general mapping loop. The host tests compare all 16 input formats and eight direct output layouts, plus 90,112 shader comparisons across 22 programs. Of those comparisons, 911 selected the model kernel.

The first hardware test with only the model translation averaged 21.90 ms of ground vertex work (fps-skin.log samples 40 through 43). The table compares fps-range.log with fps-packed.log after adding the input and output changes. Times are milliseconds per upper-screen update. Each sample covers approximately five seconds. Title animation and scene transitions vary between runs.

| Scene | Previous samples | New samples | Previous updates/s | New updates/s | Previous CPU vertex ms | New CPU vertex ms |
| --- | --- | --- | --- | --- | --- | --- |
| Title | 8 to 10 | 8 to 10 | 30.77 | 31.45 | 7.23 | 6.09 |
| Ground sequence | 22 to 25 | 22 to 25 | 23.14 | 23.79 | 21.60 | 20.43 |
| Stationary map | 32 to 35 | 32 to 35 | 23.14 | 23.00 | 13.89 | 13.75 |
| Start of 1-1 | 42 to 46 | 42 to 43 | 36.51 | 36.10 | 4.54 | 4.78 |

Only two full castle samples were available before movement began. Subsequent gameplay samples 44 and 45 ran at 25.80 and 30.79 updates/s.

Ground shading fell from 11.69 to 10.54 ms while the GPU stayed at 2.45 ms. The two runs processed about 25,350 native vertices and 45,400 triangle corners per update. The 20.43 ms vertex stage alone exceeds the 16.67 ms frame budget. On the map, CPU vertex work decreased slightly while the raster timer rose from 23.73 to 24.03 ms. GPU and CPU timings overlap.

The console download matched the packaged NRO by SHA-256. A second build produced an identical ELF. The NROs differed by 12 bytes with differences in the compiled tev.bin bundle.

## Native deko3d vertex lighting

The MODEL_LIGHTS variant of switch/native.vert consumes quaternion and view inputs for each indexed vertex. switch/gpu_lighting.cpp packs light parameters and active lookup tables once per draw. Lighting includes diffuse, specular, reflection, highlight clamping and Fresnel alpha. Shadows, bump maps, distance attenuation, active spot attenuation and unsupported lookup inputs keep the CPU path. The earlier combined shader failed during startup on the console. The tested build binds separate vertex programs for GPU lighting and ordinary draws.

Compare dist/diagnostics/fps-packed.log with fps-split.log. These are brief upper-screen measurements, with only one full sample at the start of 1-1 before movement. The light_total field counts CPU lighting lookups. It fell to zero in these samples. CPU skinning, model transforms, triangle assembly and clipping remain.

| Scene | Previous samples | New samples | Previous updates/s | New updates/s | Previous raster ms | New raster ms |
| --- | --- | --- | --- | --- | --- | --- |
| Title | 8 to 10 | 8 to 10 | 31.45 | 32.37 | 20.60 | 18.74 |
| Ground sequence | 22 to 25 | 25 to 28 | 23.79 | 24.80 | 15.41 | 13.67 |
| Stationary map | 32 to 35 | 34 to 37 | 23.00 | 24.79 | 24.03 | 21.18 |
| Start of 1-1 | 42 to 43 | 44 | 36.10 | 36.00 | 20.21 | 19.96 |

Ground GPU time increased from 2.45 to 2.59 ms. The CPU vertex stage still took 20.57 ms. A second build produced the same ELF with 13 differing bytes across lit.dksh and tev.bin. The installed NRO matched the distributed file.

Run make -f switch/Makefile test-light-packets, then python switch/test_lighting.py with ModernGL and a desktop OpenGL 4.3 context. The test compares the actual GLSL outputs against Clockwork for 256 randomized light states and both clip-space and perspective-scaled inputs. All 12,288 host channels matched exactly. The test permits a one-step rounding difference on other drivers.

## Indexed models on deko3d

The four validated rigid and smooth modes for entry points 427 and 433 use a dedicated GPU vertex program. The CPU checks the program identity, output layout, bone indices and primitive boundaries. It still builds an index list, snapshots vertex data and evaluates a final vertex for the frontend's perspective classification. Strips and fans also keep two CPU vertices for continuation. Small draws, unusual layouts, incomplete primitives and incompatible states retain their earlier paths.

- switch/submit_model.inc builds the indexed draw and snapshots the original packed streams. Sparse draws gather only referenced records. Interleaved attributes share storage.
- switch/indexed_model.h validates bone indices, clears unused palette slots and preserves stereo registers. Unused rows previously made identical draws look different to the existing packet comparison. No new cache is required.
- switch/graphics.inc binds seven vertex fields and the per-instance draw address. The model viewport follows the game viewport independently of padded target dimensions. Other draws restore the ordinary full-target viewport and disable the vertex streams.
- switch/native.vert performs bone weighting, world and camera transforms, stereo adjustment, projection, UV transforms, tint and lighting. It supplies homogeneous coordinates for hardware clipping and uses the existing fragment depth convention. GPU clipping and rounding can differ from the CPU path at polygon edges.
- switch/tiles.inc preserves ordering with ordinary draws. Packet overflow, unsupported lighting or submission failure can reconstruct the CPU triangles from the snapshot.

In this earlier build the models counter measured unique input vertices in submitted model draws, including repeated packets. It does not measure physical GPU invocations. The candidates counter counts vertices before the output and buffer checks. The native counter covers CPU shaders. Submitted triangle counts include faces that the hardware subsequently culls.

### Switch measurements for the indexed path

Compare dist/diagnostics/fps-split.log with fps-palette.log. Each sample covers approximately five seconds. Rates are top-screen updates per second. CPU and GPU timers can overlap.

| Scene | Previous samples | New samples | Previous rate | New rate | CPU vertex ms before / after | GPU ms before / after |
| --- | --- | --- | --- | --- | --- | --- |
| Title | 8 to 10 | 8 to 10 | 32.37 | 32.30 | 6.95 / 6.37 | 5.72 / 5.70 |
| Ground sequence | 25 to 28 | 20 to 21 | 24.80 | 40.97 | 20.57 / 6.40 | 2.59 / 4.35 |
| World 1 map | 34 to 37 | 48 to 50 | 24.79 | 25.85 | 13.41 / 9.49 | 9.48 / 11.12 |

The title samples did not use this shader. The map samples cover the 1-1 node and the older samples cover the nearby castle. Treat the map comparison as approximate. The ground sequence used about 24,600 indexed vertices per update. The two full samples ended before the scene transition. Movement in 1-1 varied from 26.96 to 34.80 updates/s in samples 31 through 33. At the start of the level, movement began before a matched stationary measurement could be collected.

An early direct-input build exited in the intro. The tested build uses four-lane loads for packed three-component position, normal, UV, bone and weight fields, pads the end of the stream and resets the deko3d vertex input state between paths. It completed the intro, map and entry to 1-1. The console download matched the distributed NRO. A second build produced the same ELF. The NROs differed by 18 bytes across lit.dksh, model.dksh and tev.bin.

### Indexed path tests

Run these commands from the repository root with a desktop OpenGL 4.3 context and ModernGL for the Python shader test.

```sh
make -f switch/Makefile OUT=~/build/nsmb2-native test-shaders test-packets
~/build/nsmb2-native/test-shaders build/model_packets.bin
python3 switch/test_indexed.py
```

The packet tests exercise mixed draws, replay, interleaved attributes, sparse input, aliasing of stereo and bone registers and invalid indices. Transform feedback compared 745 finite vertices with absolute W of at least one across four shader modes against the interpreter. This check covers position, depth inputs, tint and UVs. Lighting has its own comparison above.

## Single-view world map and native 16-bit surfaces

The EU game sends two top-screen command lists, with a display transfer after each, followed by a bottom-screen list. The Switch display reads only the left top image. A temporary trace in the 1-1 map view showed 8,422 triangles in each top scene, 72 in each overlay and 185 on the bottom screen. One overlay sometimes hit the existing exact packet comparison.

- `mono.h` recognizes the game's rotating LCD pairs. It requires a previously completed pair with the same command-list spacing. PICA still processes the second list's register writes and jumps. The renderer omits draws to the known 256 ? 416 top target for the second eye and mirrors the left LCD image into the unused right buffer. This is a game-specific monoscopic path. A different layout needs separate validation.
- `tiles.inc` keeps compatible overlays in the scene pass even when the first draw has depth attached. Color-only draws disable depth and stencil. A sampled target or incompatible attachment still splits the pass. The fence still completes before the command-list completion interrupt.
- `surface.comp` moves adjacent RGB565 and D16 pixels in pairs. Each warp handles one 8 ? 8 tile. The hardware targets use BGR565 and Z16 for the corresponding guest bit layout. A plane stays resident only when its dimensions and every input byte match the last native output. The renderer still exports the result to guest memory. Other formats and stencil draws use the earlier conversion path. Blending and depth comparisons can round differently at 16-bit precision.
- `submit_model.inc` submits dense input ranges directly after checking index extrema and palette validity. Sparse draws retain the gather path. For other eligible meshes, deko3d fetches indexed 96-byte vertex shader outputs and handles clipping, culling, lighting and viewport projection. The packet holds the original shaded data alive through submission. Triangles crossing the eye plane retain CPU clipping. The models counter now includes the entire submitted span for dense draws. The mesh_inputs counter counts indices.
- `command_burst.inc` handles repeated full-width writes to the shader, uniform, lighting and fog data ports. Masked writes and other register sequences still use the ordinary register handler.

### Switch measurements

Rates count top LCD changes per second. Samples are numbered from one in `dist/diagnostics/fps-*.log`. The two map runs used the 1-1 node with different life and coin counts. The camera movement and gameplay samples cover different views, so they have no paired baseline.

| Scene | Previous rate | Current rate | Palette samples | Direct samples |
| --- | ---: | ---: | --- | --- |
| Title | 32.30 | 56.16 | 8?10 | 6?8 |
| Crowded intro on the ground | 40.97 | 59.00 | 20?21 | 16?18 |
| Stationary map, 1-1 | 25.85 | 54.67 | 48?50 | 42?51 |
| Panning across the map | | 45.90 | | 31?32 |
| Playing 1-1 | | 47.38 | | 35?39 |

The intermediate mono build averaged 44.26 on the map in samples 40?55. The 16-bit surface and indexed mesh build averaged 49.66 in samples 26?30 of fps-surface.log. The direct build measured 54.87 in samples 25?28 before entering the level and 54.67 across 50 seconds after returning.

| Stationary map, per top update | Palette | Direct |
| --- | ---: | ---: |
| GPU submissions | 3.99 | 2.01 |
| CPU commands including vertex work, ms | 14.01 | 6.70 |
| CPU vertex work, ms | 9.49 | 4.06 |
| CPU raster work including waits, ms | 23.49 | 10.17 |
| Fence wait, ms | 12.17 | 4.51 |
| Prepare and upload, ms | 3.71 | 2.51 |
| Readback, ms | 1.06 | 0.53 |
| GPU setup, ms | 2.21 | 0.02 |
| GPU draw, ms | 6.50 | 3.53 |
| GPU export, ms | 2.42 | 0.54 |
| GPU total, ms | 11.12 | 4.09 |

Timing categories overlap. During map movement, CPU vertex work rose to 7.15 ms, including 3.30 ms shading, while the GPU averaged 3.87 ms. The stationary view spent 0.06 ms shading. Further improvements during camera motion need to address the remaining CPU vertex programs. The build still misses the 16.67 ms frame budget.

Run the indexed path tests above, `python3 switch/test_tiles.py`, and `python switch/test_surface.py` with ModernGL for the latter. The host checks include 640 register comparisons against the runtime, 30 surface load/store combinations and 2,980 indexed mesh outputs. The two build directories produced identical ELF files. The packaged NROs differed by 21 bytes across mesh.dksh, model.dksh and tev.bin. The tested console copy and `dist/switch/nsmb2_nx/nsmb2.nro` matched byte for byte.

Audio output is muted. Multiplayer is unsupported. Lighting is approximate and some transitions may show banding. Setup prompts repeated on restart and the file menu showed no saved 1-1 clear. Do not rely on progress persisting after exiting.
