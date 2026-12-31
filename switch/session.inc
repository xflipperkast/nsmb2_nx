// Only one NSMB2 instance. Queue a native transition on the game thread.
enum { IDLE, REQUEST, INTRO, LOADED, LEAVING, RETURNED };
static atomic_int customSlot,currentScene,coursePhase;
static atomic_bool leaveRequested;

static bool cover;
bool session_cover(void){return cover;}
int course_session(void){return customSlot;}
int course_gameplay(void){return currentScene==16&&coursePhase==LOADED?customSlot:0;}
// EU archive open, read and close. Only an active playtest serves the
// two editor buffers. The original routines handle all campaign requests.
void __real_f_003ddd24(Ctx *);
void __real_f_003dda78(Ctx *);
void __real_f_003dddb4(Ctx *);
void __wrap_f_003ddd24(Ctx *ctx){
    if(!customSlot){__real_f_003ddd24(ctx);return;}
    atomic_store(&coursePhase,INTRO);
    ctx->r[0]=1;
}
void __wrap_f_003dda78(Ctx *ctx){
    if(!customSlot){__real_f_003dda78(ctx);return;}
    // 1cee24 indexes the four area headers with r4. 401450 asks
    // for the main terrain layer with r7 as the zero-based area.
    uint32_t pc=ctx->r[14];
    ctx->r[0]=0;
    if(pc==0x1cee28&&!ctx->r[4])ctx->r[0]=COURSE_BIN;
    if(pc==0x401454&&!ctx->r[7]){
        ctx->r[0]=COURSE_LAYER;
        atomic_store(&coursePhase,LOADED);
    }
}
void __wrap_f_003dddb4(Ctx *ctx){
    if(!customSlot){__real_f_003dddb4(ctx);return;}
    if(atomic_load(&coursePhase)>=LOADED)atomic_store(&coursePhase,LEAVING);
    ctx->r[0]=1;
}
// Scene service globals used by EU 00483b7c. The caller has already
// selected a fade when leaving through the goal, pause menu or death.
static void return_title(void){
    wr8(0x5ee92a,4);wr8(0x5ee92b,0);wr8(0x5ee92c,1);wr8(0x5ee92d,0);
    wr16(0x5ee930,5);wr32(0x5ee93c,0);wr16(0x5ee868,5);
}
void __real_f_00483c2c(Ctx *);
void __wrap_f_00483c2c(Ctx *ctx){
    int sc=rd16(0x5ee932);
    currentScene=sc;
    int state=coursePhase;
    if(state==REQUEST && rd16(0x5ee930)==65535){
        uint32_t gm=rd32(0x5ec298);
        wr32(gm+304,0);wr32(gm+308,0);wr32(gm+312,0);
        Ctx request=*ctx;
        coursePhase=INTRO;
        f_002b4410(&request);
    }else if((state==LOADED||state==LEAVING)&&sc==16&&
             (leaveRequested||rd16(0x5ee930)!=65535)){
        return_title();coursePhase=LEAVING;
    }else if(state==LEAVING&&sc==5){
        coursePhase=RETURNED;
    }
    __real_f_00483c2c(ctx);
}
