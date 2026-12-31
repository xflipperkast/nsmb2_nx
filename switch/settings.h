#pragma once
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
enum { SCALE, LAYOUT, GAP, SWAP, FILTER, MASTER, STEREO, MUTE, FPS, CORNER, STICK_CYCLE, TOUCH, WORLD_TEST, WIDE, KEY_A, KEY_B, KEY_MINUS, KEY_PLUS, KEY_RIGHT, KEY_LEFT, KEY_UP, KEY_DOWN, KEY_R, KEY_L, KEY_X, KEY_Y, OPTION_COUNT };
enum { PANEL_W=1280, PANEL_H=720 };
typedef struct { int x,y,w,h; } Screen;
extern int option[OPTION_COUNT],fps,selection,page;
extern bool menu,save_error,settings_in_course;
enum { ED_A=1,ED_B=2,ED_FAST=4,ED_Y=8,ED_L=16,ED_R=32,ED_UNDO=64,ED_REDO=128,
       ED_PLUS=256,ED_MINUS=512,ED_WIDTH=1024,ED_TIME=2048,ED_LEFT=4096,ED_RIGHT=8192,
       ED_UP=16384,ED_DOWN=32768,ED_COPY=65536,ED_THEME=131072,ED_PICK=262144 };
enum { COURSE_BIN=0x1000000, COURSE_LAYER=COURSE_BIN+65536 };
bool course_prepare(int number,uint8_t *memory);
int course_session(void);
int course_gameplay(void);
bool course_capture_frame(void);
bool course_capture_wanted(void);
void course_capture_ready(const uint16_t *src);
bool course_preview_done(void);
bool session_cover(void);
void editor_return(int number);
int course_request(void);
void editor_launch_failed(void);
void editor_launched(void);
void course_loading(uint32_t *pixels,int number);
bool editor_active(void);
void editor_open(void);
bool editor_step(unsigned down,unsigned held,int tx,int ty,bool tap);
void settings_open(void);
void settings_close(void);
void settings_load(void);
bool settings_save(void);
void settings_page(int d);
void settings_move(int d);
void settings_change(int d);
Screen screen_bounds(int screen);
void settings_draw(uint32_t *pixels);
void settings_pause(bool pause);
void settings_apply(void);
unsigned settings_scale(void);
unsigned settings_wide(void);
void settings_peek(bool held);
bool settings_test_save(void);
#ifdef __cplusplus
}
#endif
