#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef unsigned Result, u32;
#define R_FAILED(x) ((x)!=0)
typedef struct { void *buffer; size_t buffer_size,data_size; } AudioOutBuffer;
static AudioOutBuffer *fifo[8];
static unsigned head,tail;
static bool running,stall;
static Result audoutInitialize(void) { return 0; }
static Result audoutStartAudioOut(void) { running=true; return 0; }
static Result audoutStopAudioOut(void) { running=false; return 0; }
static void audoutExit(void) {}
static void armDCacheFlush(void *p,size_t n) { assert(!((uintptr_t)p%4096) && n==1920); }
static Result audoutAppendAudioOutBuffer(AudioOutBuffer *b) {
    assert(tail-head<8 && b->data_size==1920 && b->buffer_size==4096);
    for(unsigned i=head;i<tail;i++) assert(fifo[i%8]!=b);
    const int16_t *s=b->buffer;
    for(int i=0;i<960;i+=2) assert(s[i]==-s[i+1]);
    fifo[(tail++)%8]=b;
    return 0;
}
static Result audoutGetReleasedAudioOutBuffer(AudioOutBuffer **b,u32 *n) {
    *n=running && !stall && tail-head>=5;
    if(*n) *b=fifo[(head++)%8];
    return 0;
}
#include "audio.inc"
int main(void) {
    start_audio();
    for(int i=0;i<32728;i++) {
        int16_t frame[]={i,-i};
        nx_audio(frame,1);
    }
    assert(tail==100 && !phase && !filled && !dropped && !underruns && running);
    stall=true;
    int16_t silence[320]={0};
    for(int i=0;i<24;i++) nx_audio(silence,160);
    assert(dropped && tail-head==8);
    stop_audio();
    assert(!running);
    puts("Audio resampling, stereo, backpressure and shutdown passed");
}
