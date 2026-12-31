// The DSP timer submits stereo PCM at 32728 Hz. Keep its callback
// nonblocking and carry the fractional sample position across ticks.
#include <stdatomic.h>
enum { blockFrames=480, audioSlots=8 };
static _Alignas(4096) int16_t pcm[audioSlots][2048];
static AudioOutBuffer output[audioSlots];
static bool busy[audioSlots], opened, started;
static atomic_uint mix_options=100;
static unsigned queued, phase, filled;
static int16_t block[blockFrames*2], previous[2];
static atomic_uint released, activeBlocks, underruns, dropped, audioError;

static void start_audio(void) {
    Result rc=audoutInitialize();
    if(R_FAILED(rc)) { audioError=rc; return; }
    opened=true;
    for(unsigned i=0;i<audioSlots;i++)
        output[i]=(AudioOutBuffer){.buffer=pcm[i],.buffer_size=sizeof pcm[i],.data_size=sizeof block};
}
static void submit_pcm(void) {
    while(queued) {
        AudioOutBuffer *done=NULL;
        u32 count=0;
        Result rc=audoutGetReleasedAudioOutBuffer(&done,&count);
        if(R_FAILED(rc)) { audioError=rc; return; }
        if(!count || !done) break;
        busy[done-output]=false;
        queued--;
        released++;
    }
    if(!queued && started) underruns++;
    unsigned id=0;
    while(id<audioSlots && busy[id]) ++id;
    if(id==audioSlots) { dropped++; return; }
    unsigned mix=atomic_load(&mix_options),volume=mix&255;
    if(mix==100) memcpy(pcm[id],block,sizeof block);
    else for(unsigned i=0;i<blockFrames*2;i+=2){
        int l=block[i],r=block[i+1];
        if(mix&256) l=r=(l+r)/2;
        pcm[id][i]=l*(int)volume/100;
        pcm[id][i+1]=r*(int)volume/100;
    }
    armDCacheFlush(pcm[id],sizeof block);
    Result rc=audoutAppendAudioOutBuffer(&output[id]);
    if(R_FAILED(rc)) { audioError=rc; return; }
    busy[id]=true;
    ++queued;
    for(unsigned i=0;i<blockFrames*2;i++)
        if(block[i]) { activeBlocks++; break; }
    if(!started && queued>=5) {
        rc=audoutStartAudioOut();
        if(R_FAILED(rc)) audioError=rc;
        else started=true;
    }
}
void nx_audio(const int16_t *src,int frames) {
    if(!opened || audioError) return;
    for(int i=0;i<frames;i++,src+=2) {
        while(phase<48000) {
            for(int ch=0;ch<2;ch++)
                block[filled*2+ch]=(previous[ch]*(48000-(int)phase)+src[ch]*(int)phase)/48000;
            phase+=32728;
            if(++filled==blockFrames) { submit_pcm(); filled=0; }
        }
        phase-=48000;
        previous[0]=src[0]; previous[1]=src[1];
    }
}
void nx_audio_stats(FILE *f) {
    fprintf(f," played=%u audible=%u empty=%u dropped=%u audio_err=%u",
        atomic_exchange(&released,0),atomic_exchange(&activeBlocks,0),
        atomic_exchange(&underruns,0),atomic_exchange(&dropped,0),atomic_load(&audioError));
}
static void stop_audio(void) {
    if(!opened) return;
    if(started) audoutStopAudioOut();
    audoutExit();
    opened=false;
}
