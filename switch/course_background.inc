// The playtest's GPU keeps a second, scenery-only color surface until the
// editor returns. Avoid SD writes and image processing during gameplay.
enum { SKY_W=800, SKY_H=480 };
static uint16_t scenery[SKY_H][SKY_W];
static int cachedTheme=-1,loaded=-1;
static uint32_t samples[THEMES][68][172];
static bool sampledTheme[THEMES];
static bool previewOnly;
static int requestedTheme;
static _Atomic(const uint16_t *) snapshot;
static atomic_int skyCountdown;
static void sky_path(char *path,int theme){
    snprintf(path,128,ROOT "scenery/%s.565",themes[theme].asset);
}
static bool load_scenery(int theme){
    if(cachedTheme==theme)return true;
    char path[128];sky_path(path,theme);
    FILE *f=fopen(path,"rb");
    if(!f)return false;
    bool ok=fread(scenery,sizeof scenery,1,f)==1&&fgetc(f)==EOF&&!ferror(f);
    fclose(f);cachedTheme=ok?theme:-1;
    return ok;
}
bool course_capture_frame(void){
    if(atomic_load(&skyCountdown)<=0)return false;
    return atomic_fetch_sub(&skyCountdown,1)==1;
}
void course_capture_ready(const uint16_t *src){atomic_store(&snapshot,src);}
bool course_preview_done(void){
    // Exit even when a special room never emits the normal scenery pass.
    if(!previewOnly)return false;
#ifdef __SWITCH__
    static u64 started;
    u64 now=armGetSystemTick();
    if(!started)started=now;
    if(atomic_load(&snapshot)||now-started>armGetSystemTickFreq()*5){
        started=0;
        return true;
    }
    return false;
#else
    return atomic_load(&snapshot)!=NULL;
#endif
}
bool course_capture_wanted(void){return atomic_load(&skyCountdown)>0;}
static bool save_scenery(void){
    const uint16_t *src=atomic_exchange(&snapshot,NULL);
    skyCountdown=0;
    if(!src)return false;
    // Rotate from the padded upper display. Skip the 16-pixel overscan.
    int nonzero=0;
    for(int y=0;y<SKY_H;y++)for(int x=0;x<SKY_W;x++){
        uint16_t p=src[(1599-x*2)*1024+959-y*2];
        nonzero+=p!=0;scenery[y][x]=p;
    }
    cachedTheme=loaded=-1;
    if(nonzero<SKY_W*SKY_H/8)return false;
    cachedTheme=requestedTheme;
    sampledTheme[requestedTheme]=false;
    if(mkdir(ROOT "scenery",0777)&&errno!=EEXIST)return false;
    char path[128];sky_path(path,requestedTheme);
    FILE *f=fopen(path,"wb");
    if(!f)return false;
    bool ok=fwrite(scenery,sizeof scenery,1,f)==1;
    return !fclose(f)&&ok;
}
static void draw_scenery(int x,int y,int w,int h){
    for(int j=0;j<h;j++)for(int i=0;i<w;i++){
        unsigned p=scenery[j*SKY_H/h][i*SKY_W/w];
        surface[(y+j)*1280+x+i]=0xff000000u|((p>>11)*255/31)|
             (((p>>5)&63)*255/63<<8)|((p&31)*255/31<<16);
    }
}
