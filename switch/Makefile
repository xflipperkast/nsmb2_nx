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
all: $(OUT)/nsmb2.nro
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
$(OUT)/%.o: $(RT)/src/%.cpp
	mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -c $< -o $@
$(OUT)/arm_ops.o: $(RT)/src/arm_ops.c | $(OUT)
	$(CC) $(CFLAGS) -c $< -o $@
$(OUT)/main.o: switch/main.c | $(OUT)
	$(CC) $(CFLAGS) -c $< -o $@
$(OUT)/nsmb2.elf: switch/runtime.cpp switch/display.cpp src/shared_font.cpp src/save_storage.cpp $(MEDIA) $(OUT)/main.o $(OUT)/arm_ops.o $(KERNEL) $(GAME) | $(OUT)
	$(CXX) -I$(PATCHED)/src $(CXXFLAGS) -specs=$(NX)/switch.specs -Wl,--gc-sections $^ -L$(NX)/lib -lnx -lm -o $@
$(OUT)/romfs/code.bin: extracted/nsmb2-eur/code.bin
	echo '596068edc3508aa8822cc389461b585d530875b02a66070fc0af25fe88e98c94  $<' | sha256sum -c -
	mkdir -p $(@D)
	cp $< $@
$(OUT)/nsmb2.nro: $(OUT)/nsmb2.elf $(OUT)/romfs/code.bin
	$(TOOLS)/nacptool --create 'NSMB2 startup test' 'nsmb2_nx' '0.1' $(OUT)/app.nacp
	$(TOOLS)/elf2nro $< $@ --nacp=$(OUT)/app.nacp --romfsdir=$(OUT)/romfs
media: $(MEDIA)
$(OUT)/raster.cpp $(OUT)/gsp.cpp &: switch/prepare_video.py $(RT)/src/video/raster.cpp $(RT)/src/hle/gsp.cpp | $(OUT)
	python3 $< $(RT)/src $(OUT)
$(OUT)/raster.o: $(OUT)/raster.cpp
	$(CXX) $(CXXFLAGS) -O3 -I$(RT)/src/video -c $< -o $@
$(OUT)/hle/gsp.o: $(OUT)/gsp.cpp
	mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -I$(RT)/src/hle -c $< -o $@
