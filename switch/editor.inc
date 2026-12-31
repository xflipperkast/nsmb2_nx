// Included by settings.c to share its panel, font cache and input pause.
#include <errno.h>
#include <sys/stat.h>
enum { EW=160, EH=16, SLOTS=99, VIEW=32, UNDO=32 };
enum { AIR, TURF, COIN, BRICK, QUESTION, POWER, WALKER, GOOMBA_STACK, PIPE, STONE, SPRING, STAR, FLOWER, BUSH, FENCE };
#include "course_parts.h"
typedef struct {
    uint8_t width,seconds50;
    uint16_t tiles[EH][EW];
    uint8_t theme,manual;
} Course;
static const uint32_t ink[]={0x294363ff,0x82d36eff,0xffdb55ff,0xdf7745ff,0xffb52fff,
    0xff778aff,0xb4694bff,0x72ddccff,0x37ad68ff,0xaabbd0ff,0xe85a50ff,0xffd600ff,0xff8653ff,0x55cc55ff,0xba8844ff};
static void starter(Course *c){
    *c=(Course){112,6};
    for(int y=14;y<EH;y++)for(int x=0;x<EW;x++)c->tiles[y][x]=TURF;

    c->tiles[11][26]=PIPE;
    for(int x=9;x<=15;x++)c->tiles[7][x]=COIN;
    c->tiles[10][10]=BRICK;
    c->tiles[10][11]=QUESTION;
    c->tiles[10][12]=POWER;
    c->tiles[10][13]=BRICK;
    c->tiles[13][18]=WALKER;
    c->tiles[13][23]=GOOMBA_STACK;
}
static bool valid_course(const Course *c){
    if(c->theme>=THEMES || (c->width!=64 && c->width!=112 && c->width!=160)||c->seconds50<2||c->seconds50>10)return false;
    for(int y=0;y<EH;y++)for(int x=0;x<EW;x++)if(!valid_part(c->tiles[y][x]))return false;
    return true;
}
#define COURSES ROOT "courses"
static void path_for(char *p,int slot){
    snprintf(p,128,COURSES "/%02d.lvl",slot+1);
}
static uint32_t checksum(const void *c,size_t len){
    uint32_t h=2166136261u;
    for(size_t i=0;i<len;i++)h=(h^((const uint8_t*)c)[i])*16777619u;
    return h;
}
static int read_course(int slot,Course *c){
    char path[128];path_for(path,slot);
    FILE *f=fopen(path,"rb");
    if(!f)return errno==ENOENT?0:-1;
    uint32_t head[2];
    memset(c,0,sizeof *c);
    bool ok=fread(head,sizeof head,1,f)==1;
    if(ok&&head[0]==0x3343324e){
        ok=fread(c,sizeof *c,1,f)==1&&checksum(c,sizeof *c)==head[1];
    }else if(ok&&(head[0]==0x3143324e||head[0]==0x3243324e)){
        uint8_t legacy[EW*EH+3]={0};
        size_t len=sizeof legacy-(head[0]==0x3143324e);
        ok=fread(legacy,len,1,f)==1&&checksum(legacy,len)==head[1];
        c->width=legacy[0];c->seconds50=legacy[1];c->theme=legacy[EW*EH+2];
        for(int y=0;y<EH;y++)for(int x=0;x<EW;x++)c->tiles[y][x]=legacy[2+y*EW+x];
    }else ok=false;
    ok=ok&&valid_course(c)&&fgetc(f)==EOF&&!ferror(f);
    fclose(f);
    return ok?1:-1;
}
static bool write_course(int slot,const Course *c){
    if((unsigned)slot>=SLOTS || !valid_course(c))return false;
    if(mkdir(COURSES,0777) && errno!=EEXIST)return false;
    char path[128],tmp[140],bak[140];
    path_for(path,slot);
    snprintf(tmp,sizeof tmp,"%s.tmp",path);
    snprintf(bak,sizeof bak,"%s.bak",path);
    FILE *f=fopen(tmp,"wb");
    if(!f)return false;
    uint32_t head[]={0x3343324e,checksum(c,sizeof *c)};
    bool ok=fwrite(head,sizeof head,1,f)==1 && fwrite(c,sizeof *c,1,f)==1;
    if(fclose(f)||!ok)return false;
    // libnx FAT rename cannot replace a file.
    bool exists=access(path,F_OK)==0;
    if(exists){
        remove(bak);
        if(rename(path,bak))return false;
    }
    if(rename(tmp,path)){
        if(exists)rename(bak,path);
        return false;
    }
    return true;
}

enum { CLOSED, LIBRARY, EDIT, DISCARD, COPY_TO, PICKER };
static int mode,slot,tool=TURF,cx=9,cy=12,scroll,revision,last,sourceSlot;
static int state[9];
static Course card[9],draft,history[UNDO],saved;
static bool dirty,stroke;
static const char *notice;
static int launch;
int course_request(void){return launch;}
void editor_launched(void){launch=0;mode=CLOSED;}
void editor_launch_failed(void){launch=0;mode=EDIT;notice="Start playtesting from the title menu. Your course is saved."; }
bool editor_active(void){return mode!=CLOSED;}
static bool load_art(void);
static void read_page(void){
    for(int i=0;i<9;i++)state[i]=read_course(slot/9*9+i,card+i);
}
void editor_open(void){
    mode=LIBRARY;notice=load_art()?NULL:"Check NSMB2-EUR.cxi and actors.n2a";read_page();
}
static void reset_terrain_tools(void);
static const char *theme_notice(const Course *c);
static void open_card(void){
    if(state[slot%9])draft=card[slot%9];else starter(&draft);
    saved=history[0]=draft;reset_terrain_tools();
    revision=last=scroll=0;cx=9;cy=12;dirty=!state[slot%9];mode=EDIT;stroke=false;
}
static void changed(void){
    dirty=!state[slot%9] || memcmp(&draft,&saved,sizeof draft);
    notice=NULL;
}
static void commit_edit(void){
    if(revision==UNDO-1){
        memmove(history,history+1,(UNDO-1)*sizeof draft);
        revision--;
    }
    history[++revision]=draft;last=revision;changed();
}
static bool store_card(void){
    if(!write_course(slot,&draft)){notice="Save failed. Check SD card space.";return false;}
    state[slot%9]=1;card[slot%9]=saved=draft;dirty=false;notice="Saved to SD";
    return true;
}
#include "course_background.inc"
#include "course_play.inc"
#include "course_palette.inc"
static void clamp_cursor(void){
    if(cx<8)cx=8;
    if(cx>draft.width-20)cx=draft.width-20;
    if(cy<0)cy=0;
    if(cy>=EH)cy=EH-1;
    if(cx<scroll+2)scroll=cx-2;
    if(cx>=scroll+VIEW-2)scroll=cx-VIEW+3;
    if(cx==8)scroll=0;
    if(scroll<0)scroll=0;
    if(scroll>draft.width-VIEW)scroll=draft.width-VIEW;
}
static void paint(int t){
    int manual=draft.manual;
    if(t>=256){
        int k=kit_id(t);
        int bit=1<<sheets[k].bank;
        if(fits_theme(t,draft.theme))manual&=~bit;
        else manual|=bit;
        ObjectInfo info=objects[k][t&255];
        if(cx+info.w>draft.width-19||cy+info.h>EH){notice="Move the object up or left";return;}
        for(int y=0;y<EH;y++)for(int x=8;x<draft.width-19;x++){
            int old=draft.tiles[y][x];
            if(old>=256 && (manual&bit) && !fits_theme(old,draft.theme) && (x!=cx||y!=cy) && kit_id(old)!=k && sheets[kit_id(old)].bank==sheets[k].bank){
                notice="One tileset per bank. Remove the conflicting objects first.";return;
            }
        }
    }
    if(t==PIPE && (cx>=draft.width-20 || cy>=14)){notice="Place a pipe higher or farther left.";return;}
    if(draft.tiles[cy][cx]==t&&manual==draft.manual)return;
    draft.manual=manual;
    draft.tiles[cy][cx]=t;
    if(stroke){history[revision]=draft;changed();}
    else commit_edit();
    stroke=true;
}
// Keep all course operations local while the guest is paused.
bool editor_step(unsigned down,unsigned held,int tx,int ty,bool tap){
    int dx=!!(down&ED_RIGHT)-!!(down&ED_LEFT),dy=!!(down&ED_DOWN)-!!(down&ED_UP);
    int shoulder=!!(down&ED_R)-!!(down&ED_L);
    if(tx<0)suppressTouch=false;
    if(mode==PICKER){pick_step(down,dx,dy,shoulder,tap,tx,ty);return false;}
    if(mode==DISCARD){
        if(down&ED_B)mode=EDIT;
        if(down&ED_FAST || ((down&ED_A) && store_card()))editor_open();
        return false;
    }
    if(mode==LIBRARY || mode==COPY_TO){
        if(!art && !(down&ED_B))return false;
        if(down&ED_B){
            if(mode==COPY_TO){slot=sourceSlot;read_page();mode=EDIT;}else mode=CLOSED;
            notice=NULL;return false;
        }
        int before=slot;
        slot=(slot+SLOTS+dx+3*dy+9*shoulder)%SLOTS;
        if(tap && tx>=64 && tx<1216 && ty>=104 && ty<614){
            slot=slot/9*9+(ty-104)/170*3+(tx-64)/384;down|=ED_A;
        }
        if(before!=slot)notice=NULL;
        if(before/9!=slot/9)read_page();
        if(down&(ED_A|ED_PLUS)){
            int status=state[slot%9];
            if(mode==COPY_TO){
                if(status)notice="Choose an empty slot";
                else if(store_card()){mode=EDIT;notice="Copy saved";}
            }else if(status<0)notice="Unreadable file. Slot protected.";
            else{
                open_card();suppressTouch=true;notice=theme_notice(&draft);
                if((down&ED_PLUS)&&status)play_card();
            }
        }
        return false;
    }
    if((down&ED_PICK)||(tap&&tx>=1064&&tx<1160&&ty<80)){
        open_parts(tab);return false;
    }
    if(tap&&tx<164&&ty<80){open_parts(THEME_TAB);return false;}
    if(tap && ty>=0 && ty<80){
        suppressTouch=true;
        if(tx<164)down|=ED_THEME;
        else if(tx<1064)choose_tool(hot[(tx-164)/60]);
        else if(tx<1160)down|=ED_MINUS;
        else down|=ED_PLUS;
    }
    if(down&ED_THEME || ((held&ED_FAST)&&(down&(ED_L|ED_R)))){
        choose_theme((draft.theme+THEMES+(shoulder<0?-1:1))%THEMES);return false;
    }
    if(down&ED_B){if(dirty)mode=DISCARD;else editor_open();return false;}
    if(down&ED_PLUS){play_card();return false;}
    if((down&ED_MINUS)&&(held&ED_FAST))down=ED_COPY;
    if(down&ED_MINUS){store_card();return false;}
    if(down&ED_COPY){mode=COPY_TO;sourceSlot=slot;notice=NULL;return false;}
    if((down&ED_UNDO)&&revision>0){draft=history[--revision];reset_terrain_tools();changed();}
    if((down&ED_REDO)&&revision<last){draft=history[++revision];reset_terrain_tools();changed();}
    if(down&ED_WIDTH){draft.width=draft.width==160?64:draft.width+48;commit_edit();}
    if(down&ED_TIME){draft.seconds50=draft.seconds50%10+1;if(draft.seconds50<2)draft.seconds50=2;commit_edit();}
    if(shoulder)choose_tool(hot[(hotIndex+HOT+shoulder)%HOT]);
    cx+=dx*((held&ED_FAST)?8:1);cy+=dy;
    bool touch=!suppressTouch&&tx>=0 && tx<1280 && ty>=80 && ty<720;
    if(!touch)clamp_cursor();
    if(touch){int k=scroll+tx/40;if(k<8||k>draft.width-20)return false;cx=k;cy=(ty-80)/40;}
    if((down&(ED_A|ED_Y))||tap)stroke=false;
    if(!touch && !(held&(ED_A|ED_Y)))stroke=false;
    else if(!touch || (cx==scroll+tx/40))paint((held&ED_Y)?AIR:tool);
    return false;
}
#include "course_view.inc"
