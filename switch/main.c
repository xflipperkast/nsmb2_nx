#include <switch.h>

#include <stdio.h>
#include <stdlib.h>
#include "funcs.h"

enum { CODE = 0x100000, CODE_SIZE = 0x503000, BSS = 0x602f40, END = 0x6c1df4 };
uint8_t *recomp_mem;
void start_guest(void);
void stop_guest(void);
const char *guest_failure(void);
bool update_controls(uint32_t buttons, int x, int y, int tx, int ty);
void draw_lcd(uint8_t *pixels, uint32_t stride);
void record_fps(void);

bool deko_start(void);
void deko_stop(void);

static bool poll_input(PadState *pad) {
    static const u64 keys[] = {
        HidNpadButton_A, HidNpadButton_B, HidNpadButton_Minus, HidNpadButton_Plus,
        HidNpadButton_Right, HidNpadButton_Left, HidNpadButton_Up, HidNpadButton_Down,
        HidNpadButton_R, HidNpadButton_L, HidNpadButton_X, HidNpadButton_Y
    };
    uint32_t buttons = 0;
    for (unsigned i = 0; i < sizeof keys / sizeof keys[0]; ++i)
        if (padGetButtons(pad) & keys[i]) buttons |= 1u << i;
    HidAnalogStickState stick = padGetStickPos(pad, 0);
    HidTouchScreenState touch = {0};
    hidGetTouchScreenStates(&touch, 1);
    return update_controls(buttons, stick.x, stick.y,
        touch.count ? (int)touch.touches[0].x : -1, touch.count ? (int)touch.touches[0].y : -1);
}

static void boot(void) {
    if (appletGetAppletType() != AppletType_Application &&
        appletGetAppletType() != AppletType_SystemApplication) {
        puts("Hold R while launching a game to enter application mode.");
        return;
    }
    recomp_mem = calloc(1, 0x20000000);
    if (!recomp_mem) { puts("Guest memory allocation failed"); return; }
    if (R_FAILED(romfsInit())) { puts("Cannot mount RomFS"); return; }
    FILE *f = fopen("romfs:/code.bin", "rb");
    bool loaded = f && fread(recomp_mem + CODE, 1, CODE_SIZE, f) == CODE_SIZE;
    if (f) fclose(f);
    bool graphics = deko_start();
    romfsExit();
    if (!graphics) { puts("Cannot load deko3d shader"); return; }
    if (!loaded || rd32(CODE + 64) != BSS || rd32(CODE + 68) != END) {
        puts("Unexpected code image");
        return;
    }

    printf("%zu recompiled functions loaded\n", recomp_function_count);
    Ctx cpu = {0};
    uint8_t before = rd8(BSS - 1);
    memset(recomp_mem + BSS, 0xa5, END - BSS);
    wr8(BSS - 1, 0x4b);
    wr8(END, 0x37);
    f_00100024(&cpu);
    if (cpu.r[0] != END || cpu.r[1] != END || rd8(BSS - 1) != 0x4b || rd8(END) != 0x37) {
        puts("BSS boundary failure");
        return;
    }
    for (uint32_t i = BSS; i < END; ++i)
        if (rd8(i)) { puts("BSS clear failure"); return; }
    printf("BSS passed (%u bytes)\n", END - BSS);
    wr8(BSS - 1, before);
    wr8(END, 0);
    puts("Starting guest entry 00100000");
    consoleUpdate(NULL);
    start_guest();
}

void nx_stop_vertices(void);
void nx_vertex_core(int lane) {
    svcSetThreadCoreMask(CUR_THREAD_HANDLE, lane, 1ULL << lane);
}

void nx_timer_core(void) {
    svcSetThreadCoreMask(CUR_THREAD_HANDLE, 2, 1ULL << 2);
}

int main(void) {
    consoleInit(NULL);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    hidInitializeTouchScreen();
    puts("\n  NSMB2 EUR   /   ARM64 startup diagnostics\n");
    consoleUpdate(NULL);
    boot();
    svcSetThreadCoreMask(CUR_THREAD_HANDLE, 1, 1ULL << 1);
    bool reported = false;
    Framebuffer fb = {0};
    bool video = false;
    puts("\nPress ZL + ZR to exit");
    while (appletMainLoop()) {
        padUpdate(&pad);
        const u64 quit = HidNpadButton_ZL | HidNpadButton_ZR;
        if ((padGetButtons(&pad) & quit) == quit) break;
        bool dirty = poll_input(&pad);
        record_fps();
        if (!reported && guest_failure()) {
            if (video) {
                framebufferClose(&fb);
                consoleInit(NULL);
                video = false;
            }
            printf("\nGuest stopped\n%s\n", guest_failure());
            reported = true;
        }
        if (dirty && !reported && !video) {
            consoleExit(NULL);
            Result rc = framebufferCreate(&fb, nwindowGetDefault(), 1280, 720, PIXEL_FORMAT_RGBA_8888, 2);
            if (R_SUCCEEDED(rc)) {
                rc = framebufferMakeLinear(&fb);
                if (R_FAILED(rc)) framebufferClose(&fb);
            }
            if (R_FAILED(rc)) {
                consoleInit(NULL);
                printf("Framebuffer error %x\n", (unsigned)rc);
                reported = true;
            } else video = true;
        }
        if (!video) consoleUpdate(NULL);
        else if (dirty) {
            u32 stride;
            uint8_t *pixels = framebufferBegin(&fb, &stride);
            draw_lcd(pixels, stride);
            framebufferEnd(&fb);
        } else svcSleepThread(2000000);
    }
    stop_guest();
    nx_stop_vertices();
    deko_stop();
    free(recomp_mem);
    if (video) framebufferClose(&fb);
    else consoleExit(NULL);
    return 0;
}
