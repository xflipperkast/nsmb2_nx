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

The build checks the code image hash, compiles the compute shader, embeds both in the NRO and verifies the CXI before packaging. Use an empty OUT directory for a clean build.

## Native vertex programs

`native_shader.py` reads the DVLB libraries in the local executable and CXI. It resolves shader calls, branch targets, and return addresses ahead of time. GCC specializes Clockwork's arithmetic for each instruction and swizzle. The 12 libraries in the European release supply 22 entry points. The resulting C++ stays in the build directory.

At draw time the backend checks the uploaded instructions, swizzle table and entry point. A match runs native AArch64 code with the current uniforms. Other programs use the NEON interpreter and vertex cache. Both paths run on the CPU.

Run the following checks from the repository root in Ubuntu with g++ installed.

```sh
make -f switch/Makefile OUT=~/build/nsmb2-native test-shaders
python3 switch/test_tiles.py
```

The shader test compares 512 randomized inputs per entry point against the unmodified interpreter on the host. The second test checks tile relocation and invalidation, plus conversion to RGB8 for five input formats and both display orientations.

## Renderer and measurements

The Switch backend groups draws and bins triangles into 8×8 tiles. It submits a deko3d compute shader for coverage, texturing, combiner operations, fog, depth, stencil and blending. Unsupported batches can fall back to CPU rasterization. The CPU still assembles triangles, prepares lighting and handles display transfers and presentation. GPU results are synchronized back to guest memory. The cache compares ordered primitives and their state, texture contents and initial target data before reusing a tile.

The application appends five-second samples to `sdmc:/switch/nsmb2_nx/fps.log`. Top flips count changes in the upper LCD buffer address. They measure game updates independently of display refresh and can miss in-place updates. The triangle counters cover rasterization only. Timings overlap, including vertex processing within command processing.

The `native` and `fallback` fields count vertex calls by path. On hardware the original interpreter build recorded 5.4–5.6 top flips per second on the title menu and about 4 on file selection. Native vertex programs alone brought the title to about 7. With tile and display optimizations the title measured 7.8–8.2 and file selection about 8. The target is 60. During the title samples GPU waits took about 2.7 seconds per five seconds. The compute backend still waits after each batch.

The packaged build reached World 1-1. Near the level entrance the map averaged about 3.8 top flips per second and the start of the level settled at 6.8–7.0. Movement, jumping and pause worked. In a representative five-second level sample, vertex processing took 0.27 seconds and GPU waits took 3.61 seconds.

Audio output is muted. Multiplayer is unsupported. Lighting is approximate and some transitions show banding or speckles. Setup prompts repeated in testing and save persistence is unverified.
