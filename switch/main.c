#include <switch.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "funcs.h"
#include "audio.inc"
#include "settings.h"

enum { CODE = 0x100000, CODE_SIZE = 0x503000, BSS = 0x602f40, END = 0x6c1df4 };
uint8_t *recomp_mem;
void start_guest(void);
void stop_guest(void);
const char *guest_failure(void);
bool update_controls(uint32_t buttons, int x, int y, int tx, int ty);
void draw_lcd(uint8_t *pixels, uint32_t stride,size_t bytes);
void wait_lcd(void);
void start_profile(void);
void stop_profile(void);

bool deko_start(void);
void deko_stop(void);

#include "session.inc"
static u64 blocked;
static bool block_touch;
static void apply_options(void){
    settings_apply();
    atomic_store(&mix_options,(option[MUTE]?0:option[MASTER]) | (option[STEREO]?0:256));
}

static unsigned edit_keys(u64 b){
    static const u64 mask[]={
        HidNpadButton_A,HidNpadButton_B,HidNpadButton_X,HidNpadButton_Y,
        HidNpadButton_L,HidNpadButton_R,HidNpadButton_ZL,HidNpadButton_ZR,
        HidNpadButton_Plus,HidNpadButton_Minus,HidNpadButton_StickL,HidNpadButton_StickR,
        HidNpadButton_Left|HidNpadButton_StickLLeft,HidNpadButton_Right|HidNpadButton_StickLRight,
        HidNpadButton_Up|HidNpadButton_StickLUp,HidNpadButton_Down|HidNpadButton_StickLDown};
    unsigned result=0;
    for(unsigned i=0;i<16;i++)if(mask[i]&b)result|=1u<<i;
    return result;
}
static bool poll_input(PadState *pad) {
    u64 down=padGetButtonsDown(pad),held=padGetButtons(pad);
    blocked&=held;
    bool refresh=false;
    if(!customSlot&&!menu&&atomic_load(&currentScene)==5&&(down&HidNpadButton_X)){
        settings_pause(true);menu=true;editor_open();
        update_controls(0,0,0,-1,-1);return true;
    }
    if(menu){
        if(editor_active()){
            static u64 repeat;
            static bool touching,xTap;
            unsigned d=edit_keys(down),h=edit_keys(held);
            u64 now=armGetSystemTick();
            if(d&0xf000)repeat=now+armGetSystemTickFreq()/4;
            else if((h&0xf000)&&now>=repeat){d|=h&0xf000;repeat=now+armGetSystemTickFreq()/18;}
            HidTouchScreenState t={0};
            hidGetTouchScreenStates(&t,1);
            bool finger=option[TOUCH]&&t.count;
            bool tap=finger&&!touching;
            if(d&ED_FAST)xTap=true;
            if(d&~ED_FAST)xTap=false;
            if(xTap&&!(h&ED_FAST)){d|=ED_PICK;xTap=false;}
            if(!d&&!finger&&!touching)return false;
            touching=finger;
            editor_step(d,h,finger?(int)t.touches[0].x:-1,finger?(int)t.touches[0].y:-1,tap);
            int number=course_request();
            if(number){
                int sc=atomic_load(&currentScene);
                if((sc==4||sc==5)&&rd16(0x5ee930)==65535&&course_prepare(number,recomp_mem)){
                    atomic_store(&mix_options,0);
                    settings_apply();
                    cover=true;leaveRequested=false;customSlot=number;settings_in_course=true;coursePhase=REQUEST;
                    editor_launched();menu=false;blocked=held;settings_peek(false);
                    settings_pause(false);
                }else editor_launch_failed();
            }
            return true;
        }else if(!customSlot&&(down&HidNpadButton_X)){editor_open();return true;}
        if(down&(HidNpadButton_B|HidNpadButton_ZL)){
            save_error=!settings_save();
            apply_options();
            menu=false;
            blocked=held;
            block_touch=true;
            update_controls(0,0,0,-1,-1);
            settings_pause(false);
            return true;
        }
        if(down&HidNpadButton_L)settings_page(-1);
        if(down&HidNpadButton_R)settings_page(1);
        if(down&(HidNpadButton_Up|HidNpadButton_StickLUp))settings_move(-1);
        if(down&(HidNpadButton_Down|HidNpadButton_StickLDown))settings_move(1);
        if(down&(HidNpadButton_Left|HidNpadButton_StickLLeft))settings_change(-1);
        if(down&(HidNpadButton_Right|HidNpadButton_StickLRight|HidNpadButton_A))settings_change(1);
        return down!=0;
    }
    if(down&HidNpadButton_ZL){
        settings_pause(true);
        menu=true;
        update_controls(0,0,0,-1,-1);
        return true;
    }
    u64 cycle=option[STICK_CYCLE]==1?HidNpadButton_StickR:option[STICK_CYCLE]==2?HidNpadButton_StickL:0;
    if(down&cycle){
        option[LAYOUT]=(option[LAYOUT]+1)%5;
        save_error=!settings_save();
        refresh=true;
    }
    held&=~blocked;
    static const u64 keys[] = {
        HidNpadButton_A, HidNpadButton_B, HidNpadButton_Minus, HidNpadButton_Plus,
        HidNpadButton_Right, HidNpadButton_Left, HidNpadButton_Up, HidNpadButton_Down,
        HidNpadButton_R, HidNpadButton_L, HidNpadButton_X, HidNpadButton_Y, HidNpadButton_ZR
    };
    bool peek=!!(held&HidNpadButton_ZR);
    uint32_t buttons = 0;
    for (unsigned i = 0; i < OPTION_COUNT-KEY_A; ++i)
        if (held & keys[option[KEY_A+i]]) {
            if(option[KEY_A+i]==12)peek=false;
            buttons |= 1u << i;
        }
    settings_peek(peek);
    HidAnalogStickState stick = padGetStickPos(pad, 0);
    HidTouchScreenState touch = {0};
    hidGetTouchScreenStates(&touch, 1);
    if(!touch.count) block_touch=false;
    if(block_touch || !option[TOUCH]) touch.count=0;
    if(blocked&(HidNpadButton_StickLLeft|HidNpadButton_StickLRight|HidNpadButton_StickLUp|HidNpadButton_StickLDown))
        stick.x=stick.y=0;
    return update_controls(buttons, stick.x, stick.y,
        touch.count ? (int)touch.touches[0].x : -1, touch.count ? (int)touch.touches[0].y : -1) || refresh;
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
    start_audio();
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
    settings_load();
    settings_open();
    apply_options();
    boot();
    // Keep framebuffer conversion off the 4x graphics submission lane.
    extern bool nx_async_display(void);
    int displayCore=nx_async_display()?2:1;
    svcSetThreadCoreMask(CUR_THREAD_HANDLE, displayCore, 1ULL << displayCore);
    bool reported = false;
    Framebuffer fb = {0};
    bool video = false;
    puts("\nPress ZL + ZR to exit");
    start_profile();
    while (appletMainLoop()) {
        padUpdate(&pad);
        const u64 quit = HidNpadButton_ZL | HidNpadButton_ZR;
        if (!editor_active() && (padGetButtons(&pad) & quit) == quit) break;
        bool dirty;
        if(customSlot){
            if(!menu&&(padGetButtonsDown(&pad)&HidNpadButton_Minus))leaveRequested=true;

            int state=coursePhase;
            if(state==LOADED&&currentScene==16&&course_preview_done())leaveRequested=true;
            if(state==RETURNED){
                settings_pause(true);
                int number=customSlot;customSlot=0;settings_in_course=false;coursePhase=IDLE;
                settings_peek(false);
                cover=false;menu=true;blocked=padGetButtons(&pad);
                update_controls(0,0,0,-1,-1);
                editor_return(number);apply_options();dirty=true;
            }else if(state==LOADED&&currentScene==16&&!leaveRequested){
                if(cover){cover=false;apply_options();}
                dirty=poll_input(&pad);
            }else{
                cover=true;
                dirty=update_controls(0,0,0,-1,-1);
            }
        }else dirty=poll_input(&pad);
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
            // Every block-linear buffer needs black borders.
            if (R_SUCCEEDED(rc)) memset(fb.buf,0,(size_t)fb.fb_size*fb.num_fbs);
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
            draw_lcd(pixels, stride,fb.fb_size);
            framebufferEnd(&fb);
        } else if(menu) svcSleepThread(5000000);
        else wait_lcd();
    }
    if(menu)settings_pause(false);
    settings_close();
    stop_profile();
    stop_guest();
    stop_audio();
    nx_stop_vertices();
    deko_stop();
    free(recomp_mem);
    if (video) framebufferClose(&fb);
    else consoleExit(NULL);
    return 0;
}
