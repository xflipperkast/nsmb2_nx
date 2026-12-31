DEVKITPRO ?= /opt/devkitpro
NX := $(DEVKITPRO)/libnx
CC := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-gcc
CXX := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-g++
TOOLS := $(DEVKITPRO)/tools/bin
RT := build/upstream/clockwork-master/runtime
GEN := generated/nsmb2-eur
OUT := build/nx
CFLAGS := -O2 -ffp-contract=off -fPIE -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -D__SWITCH__ -I$(NX)/include -I$(RT)/include -I$(GEN) -ffunction-sections -fdata-sections
GAME := $(patsubst $(GEN)/%.c,$(OUT)/%.o,$(wildcard $(GEN)/*.c))
.PHONY: all game media package
.DELETE_ON_ERROR:
all: $(OUT)/nsmb2.nro
package: $(OUT)/nsmb2.nro build/nx/actors.n2a extracted/NSMB2-EUR.cxi extracted/shared-font.bcfnt extracted/mii.romfs
	python3 tools/verify_extraction.py extracted/NSMB2-EUR.cxi
	mkdir -p dist/switch/nsmb2_nx
	cp $^ dist/switch/nsmb2_nx/
game: $(GAME)
$(OUT):
	mkdir -p $@
$(OUT)/%.o: $(GEN)/%.c $(GEN)/funcs.h $(RT)/include/recomp.h switch/Makefile | $(OUT)
	$(CC) $(CFLAGS) -c $< -o $@
MEDIA := $(addprefix $(OUT)/,hle/gsp.o hle/hid.o hle/dsp.o hle/y2r.o hle/offline.o hle/cecd.o hle/frd.o audio/dsp_hle.o video/pica.o video/lighting.o video/shader.o video/texture.o video/transfer.o video/widescreen.o raster.o)
KERNEL := $(addprefix $(OUT)/,kernel/kernel.o kernel/svc.o hle/service.o hle/err.o hle/srv.o hle/apt.o hle/stubs.o hle/fs.o hle/ptm.o dump.o cfg.o)
$(OUT)/cfg.o: $(RT)/src/hle/cfg.cpp switch/prepare_cfg.py | $(OUT)
	python3 switch/prepare_cfg.py $< $(OUT)/cfg.cpp
	$(CXX) $(CXXFLAGS) -I$(RT)/src/hle -c $(OUT)/cfg.cpp -o $@
CXXFLAGS := $(CFLAGS) -std=gnu++20 -I$(RT)/src -I$(RT)/src/kernel -Iswitch -Isrc
PATCHED := $(OUT)/patched
$(PATCHED)/stamp: tools/prepare_runtime.py | $(OUT)
	python3 $< $(RT) $(PATCHED)
	touch $@
$(OUT)/hle/fs.o: $(PATCHED)/stamp switch/prepare_fs.py
	mkdir -p $(@D)
	python3 switch/prepare_fs.py $(PATCHED)/src/hle/fs.cpp $(OUT)/fs.cpp
	$(CXX) -I$(PATCHED)/src -I$(PATCHED)/src/hle $(CXXFLAGS) -c $(OUT)/fs.cpp -o $@
$(OUT)/hle/err.o $(OUT)/hle/apt.o $(OUT)/dump.o: $(OUT)/%.o: $(PATCHED)/stamp
	mkdir -p $(@D)
	$(CXX) -I$(PATCHED)/src $(CXXFLAGS) -c $(PATCHED)/src/$*.cpp -o $@
$(OUT)/kernel/kernel.cpp $(OUT)/kernel/svc.cpp &: switch/prepare_kernel.py $(RT)/src/kernel/kernel.cpp $(RT)/src/kernel/svc.cpp
	python3 $< $(RT)/src/kernel $(OUT)/kernel
$(OUT)/kernel/%.o: $(OUT)/kernel/%.cpp switch/lifetime.h
	$(CXX) $(CXXFLAGS) -c $< -o $@
$(OUT)/video/lighting.o: switch/gpu_lighting.cpp $(RT)/src/video/lighting.cpp
	mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -c $< -o $@
$(OUT)/%.o: $(RT)/src/%.cpp
	mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -c $< -o $@
$(OUT)/arm_ops.o: $(RT)/src/arm_ops.c | $(OUT)
	$(CC) $(CFLAGS) -c $< -o $@
PORTLIBS := $(DEVKITPRO)/portlibs/switch
$(OUT)/settings.o: switch/settings.c switch/settings.h switch/editor.inc switch/course_play.inc switch/course_view.inc switch/course_art.h switch/course_index.h switch/course_parts.h switch/course_background.inc switch/course_icons.inc switch/course_palette.inc switch/course_picker.inc | $(OUT)
	$(CC) $(CFLAGS) -I$(PORTLIBS)/include/freetype2 -I$(PORTLIBS)/include -c $< -o $@
$(OUT)/switch/display.o $(OUT)/switch/deko.o $(OUT)/switch/runtime.o: switch/settings.h
$(OUT)/main.o: switch/main.c switch/session.inc switch/audio.inc switch/settings.h | $(OUT)
	$(CC) $(CFLAGS) -c $< -o $@
$(OUT)/switch/%.o: switch/%.cpp $(PATCHED)/stamp switch/lifetime.h
	mkdir -p $(@D)
	$(CXX) -I$(PATCHED)/src $(CXXFLAGS) -c $< -o $@
$(OUT)/src/%.o: src/%.cpp $(PATCHED)/stamp
	mkdir -p $(@D)
	$(CXX) -I$(PATCHED)/src $(CXXFLAGS) -c $< -o $@
$(OUT)/native.cpp: $(RT)/src/video/shader.cpp switch/native_shader.py extracted/nsmb2-eur/code.bin extracted/NSMB2-EUR.cxi | $(OUT)
	python3 switch/native_shader.py $< $@ extracted/nsmb2-eur/code.bin extracted/NSMB2-EUR.cxi
$(OUT)/native.o: $(OUT)/native.cpp switch/skin.inc
	$(CXX) $(CXXFLAGS) -O3 -fno-math-errno -I$(RT)/src/video -c $< -o $@
.PHONY: test-packets
test-packets: $(OUT)/raster.cpp
	g++ -O2 -std=c++20 -ffunction-sections -fdata-sections -Wl,--gc-sections -Iswitch -I$(OUT) -I$(RT)/src -I$(RT)/src/video -I$(RT)/include switch/test_packets.cpp -o $(OUT)/test-packets
	$(OUT)/test-packets
.PHONY: test-light-packets
test-light-packets: | $(OUT)
	mkdir -p build
	g++ -O2 -std=c++20 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wno-subobject-linkage -I$(RT)/src -I$(RT)/include switch/test_lighting.cpp -o $(OUT)/test-lighting
	$(OUT)/test-lighting > build/light_packets.bin
.PHONY: test-shaders
test-shaders: $(OUT)/native.cpp
	g++ -O2 -ffp-contract=off -fno-math-errno -std=c++20 -Iswitch -I$(OUT) -I$(RT)/src -I$(RT)/src/video switch/test_shader.cpp $(RT)/src/video/shader.cpp -o $(OUT)/test-shaders
	$(OUT)/test-shaders
$(OUT)/nsmb2.elf: $(addprefix $(OUT)/,switch/runtime.o switch/display.o switch/deko.o src/shared_font.o src/save_storage.o native.o) $(MEDIA) $(OUT)/main.o $(OUT)/settings.o $(OUT)/arm_ops.o $(KERNEL) $(GAME) | $(OUT)
	$(CXX) -I$(PATCHED)/src $(CXXFLAGS) -specs=$(NX)/switch.specs -Wl,--gc-sections,--wrap=f_003dda78,--wrap=f_003ddd24,--wrap=f_003dddb4,--wrap=f_00483c2c $^ -L$(NX)/lib -L$(PORTLIBS)/lib -ldeko3d -Wl,--start-group -lfreetype -lpng -lz -lbz2 -lharfbuzz -Wl,--end-group -lnx -lm -o $@
$(OUT)/romfs/code.bin: extracted/nsmb2-eur/code.bin
	echo '596068edc3508aa8822cc389461b585d530875b02a66070fc0af25fe88e98c94  $<' | sha256sum -c -
	mkdir -p $(@D)
	cp $< $@
$(OUT)/romfs/raster.dksh: switch/raster.comp
	mkdir -p $(@D)
	$(TOOLS)/uam -s comp -o $@ $<
$(OUT)/romfs/mesh.dksh: switch/native.vert
	mkdir -p $(@D)
	sed '1a #define MODEL_LIGHTS 1\n#define SHADED_MESH 1' $< > $(OUT)/mesh.vert
	$(TOOLS)/uam -s vert -o $@ $(OUT)/mesh.vert
$(OUT)/romfs/model.dksh: switch/native.vert
	mkdir -p $(@D)
	sed '1a #define MODEL_LIGHTS 1\n#define INDEXED_MODEL 1' $< > $(OUT)/model.vert
	$(TOOLS)/uam -s vert -o $@ $(OUT)/model.vert
$(OUT)/romfs/lit.dksh: switch/native.vert
	mkdir -p $(@D)
	sed '1a #define MODEL_LIGHTS' $< > $(OUT)/lit.vert
	$(TOOLS)/uam -s vert -o $@ $(OUT)/lit.vert
$(OUT)/romfs/native.dksh: switch/native.vert
	mkdir -p $(@D)
	$(TOOLS)/uam -s vert -o $@ $<
$(OUT)/SAMPLERS.glsl $(OUT)/tev.inc $(OUT)/romfs/tev.bin &: switch/raster.comp switch/compile_tev.py switch/tev.txt | $(OUT)
	mkdir -p $(OUT)/romfs
	python3 switch/compile_tev.py $(OUT) $(TOOLS)/uam
$(OUT)/romfs/SAMPLERS.dksh: $(OUT)/SAMPLERS.glsl
	mkdir -p $(@D)
	$(TOOLS)/uam -s frag -o $@ $<
$(OUT)/romfs/LOAD16.dksh $(OUT)/romfs/STORE16.dksh $(OUT)/romfs/STORE4X.dksh: $(OUT)/romfs/%.dksh: switch/surface.comp
	mkdir -p $(@D)
	sed '1a #define $*' $< > $(OUT)/$*.glsl
	$(TOOLS)/uam -s comp -o $@ $(OUT)/$*.glsl
$(OUT)/romfs/DECODE.dksh $(OUT)/romfs/GRAPHICS.dksh $(OUT)/romfs/IMPORT.dksh $(OUT)/romfs/EXPORT.dksh: $(OUT)/romfs/%.dksh: switch/raster.comp
	mkdir -p $(@D)
	sed '1a #define $*' $< > $(OUT)/$*.glsl
	$(TOOLS)/uam -s $(if $(filter GRAPHICS SAMPLERS,$*),frag,comp) -o $@ $(OUT)/$*.glsl
$(OUT)/switch/deko.o: CXXFLAGS += -I$(OUT)
$(OUT)/switch/deko.o $(OUT)/raster.o: switch/texture_sources.h
$(OUT)/switch/deko.o: switch/render_scale.h switch/graphics.inc switch/textures.inc $(OUT)/tev.inc
$(OUT)/nsmb2.nro: $(OUT)/nsmb2.elf $(OUT)/romfs/code.bin $(addprefix $(OUT)/romfs/,raster.dksh native.dksh lit.dksh model.dksh mesh.dksh SAMPLERS.dksh tev.bin DECODE.dksh GRAPHICS.dksh IMPORT.dksh EXPORT.dksh LOAD16.dksh STORE16.dksh STORE4X.dksh)
	$(TOOLS)/nacptool --create 'NSMB2 deko3d' 'nsmb2_nx' '0.2' $(OUT)/app.nacp
	$(TOOLS)/elf2nro $< $@ --nacp=$(OUT)/app.nacp --romfsdir=$(OUT)/romfs
media: $(MEDIA)
$(OUT)/raster.cpp $(OUT)/gsp.cpp $(OUT)/pica.cpp $(OUT)/transfer.cpp &: switch/prepare_video.py $(RT)/src/video/raster.cpp $(RT)/src/hle/gsp.cpp $(RT)/src/video/pica.cpp $(RT)/src/video/transfer.cpp | $(OUT)
	python3 $< $(RT)/src $(OUT)
$(OUT)/video/transfer.o: $(OUT)/transfer.cpp switch/transfer.inc
	mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -O3 -I$(RT)/src/video -c $< -o $@
$(OUT)/video/pica.o: $(OUT)/pica.cpp switch/vertex_cache.inc switch/vertex_feed.inc switch/indexed_model.h switch/model_output.inc switch/geometry.inc switch/submit_model.inc switch/command_burst.inc
	mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -O3 -I$(RT)/src/video -c $< -o $@
$(OUT)/raster.o: $(OUT)/raster.cpp switch/tiles.inc switch/indexed_model.h switch/model_output.inc
	$(CXX) $(CXXFLAGS) -O3 -I$(RT)/src/video -c $< -o $@
$(OUT)/hle/gsp.o: $(OUT)/gsp.cpp switch/mono.h
	mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -I$(RT)/src/hle -c $< -o $@
$(OUT)/video/shader.o: $(RT)/src/video/shader.cpp switch/prepare_shader.py
	mkdir -p $(@D)
	python3 switch/prepare_shader.py $< $(OUT)/shader.cpp
	$(CXX) $(CXXFLAGS) -O3 -fno-math-errno -I$(RT)/src/video -c $(OUT)/shader.cpp -o $@
