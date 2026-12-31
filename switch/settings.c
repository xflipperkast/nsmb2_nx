// Shared visual design and font rendering adapted from the local NSMBDS NX port.
#include "settings.h"
#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <stdatomic.h>

static const struct { const char *key,*name,*detail; int min,max,step; } rows[]={
    {"resolution","3D resolution","Internal resolution for deko3d polygons",2,4,2},
    {"layout","Screen layout","Arrange the two 3DS displays",0,4,1},
    {"screen_gap","Screen spacing","Space between stacked screens",0,4,1},
    {"swap_screens","Swap screens","Reverse the two screen positions",0,1,1},
    {"smooth_filter","Screen filtering","Choose how resized screens are sampled",0,1,1},
    {"volume","Master volume","All game audio",0,100,5},
    {"stereo","Audio output","Play stereo or mix both channels to mono",0,1,1},
    {"mute","Mute","Silence the game without changing volume",0,1,1},
    {"show_fps","FPS counter","Show the rate of unique game frames",0,1,1},
    {"fps_position","FPS counter position","Choose a corner for the counter",0,3,1},
    {"layout_button","Switch screens","Cycle layouts with a stick click",0,2,1},
    {"touch","Touch input","Touch the lower 3DS screen",0,1,1},
    {"world_test","All worlds unlocked","Use a separate test save on next launch",0,1,1},
    {"solo_widescreen","Widescreen","16:9 camera. Hold ZR to show both screens.",0,2,1},
    {"key_a","3DS A","Choose a Switch button to assign",0,12,1},
    {"key_b","3DS B","Choose a Switch button to assign",0,12,1},
    {"key_minus","3DS Minus","Choose a Switch button to assign",0,12,1},
    {"key_plus","3DS Plus","Choose a Switch button to assign",0,12,1},
    {"key_right","3DS Right","Choose a Switch button to assign",0,12,1},
    {"key_left","3DS Left","Choose a Switch button to assign",0,12,1},
    {"key_up","3DS Up","Choose a Switch button to assign",0,12,1},
    {"key_down","3DS Down","Choose a Switch button to assign",0,12,1},
    {"key_r","3DS R","Choose a Switch button to assign",0,12,1},
    {"key_l","3DS L","Choose a Switch button to assign",0,12,1},
    {"key_x","3DS X","Choose a Switch button to assign",0,12,1},
    {"key_y","3DS Y","Choose a Switch button to assign",0,12,1},

};
static const struct {const char *name; int count; int ids[14];} tabs[]={
    {"Display",6,{SCALE,LAYOUT,WIDE,GAP,SWAP,FILTER}},
    {"Audio",3,{MASTER,STEREO,MUTE}},
    {"Controls & HUD",2,{FPS,CORNER}},
    {"Controller",14,{STICK_CYCLE,TOUCH,KEY_A,KEY_B,KEY_X,KEY_Y,KEY_L,KEY_R,KEY_PLUS,KEY_MINUS,KEY_UP,KEY_DOWN,KEY_LEFT,KEY_RIGHT}},
    {"Mods",1,{WORLD_TEST}}
};
int option[OPTION_COUNT]={4,0,0,0,0,100,1,0,1,0,1,1,1,1,0,1,2,3,4,5,6,7,8,9,10,11};
int fps,selection;
bool menu,save_error,settings_in_course;
static atomic_uint scale=4,wide=1;
static atomic_bool peek;
unsigned settings_wide(void){return atomic_load(&peek)?0:atomic_load(&wide);}
void settings_peek(bool held){atomic_store(&peek,held);}
static bool test_save,force_normal;
unsigned settings_scale(void){return atomic_load(&scale);}
bool settings_test_save(void){return test_save;}
void settings_apply(void){atomic_store(&scale,option[SCALE]);atomic_store(&wide,option[WIDE]);}
#ifdef __SWITCH__
#define ROOT "sdmc:/switch/nsmb2_nx/"
#else
#define ROOT ""
#endif
static const char file[]=ROOT "NSMB2_NX.ini";
void settings_load(void){
    FILE *f=fopen(file,"r");
    char line[96],key[40];
    int v;
    if(f){
        while(fgets(line,sizeof line,f)){
            if(sscanf(line,"%39[^=]=%d",key,&v)!=2)continue;
            for(int i=0;i<OPTION_COUNT;i++)
                if(!strcmp(rows[i].key,key)&&v>=rows[i].min&&v<=rows[i].max&&
                   (v-rows[i].min)%rows[i].step==0)option[i]=v;
        }
        fclose(f);
    }
    f=fopen(ROOT "normal-save.flag","r");
    force_normal=f!=NULL;
    if(f)fclose(f);
    test_save=!force_normal && option[WORLD_TEST];
    unsigned assigned=0;
    for(int i=KEY_A;i<OPTION_COUNT;i++){
        unsigned bit=1u<<option[i];
        if(assigned&bit){
            for(int j=KEY_A;j<OPTION_COUNT;j++) option[j]=j-KEY_A;
            break;
        }
        assigned|=bit;
    }
    settings_apply();
}
bool settings_save(void){
    FILE *f=fopen(file,"w");
    if(!f)return false;
    for(int i=0;i<OPTION_COUNT;i++)fprintf(f,"%s=%d\n",rows[i].key,option[i]);
    bool ok=!ferror(f);
    return fclose(f)==0 && ok;
}
void settings_change(int d){
    if(selection==WORLD_TEST && force_normal)return;
    int i=selection;
    int v=option[i]+d*rows[i].step;
    v=v>rows[i].max?rows[i].min:v<rows[i].min?rows[i].max:v;
    // Keep every game action accessible. Exchange a conflicting binding.
    if(i>=KEY_A)for(int j=KEY_A;j<OPTION_COUNT;j++)
        if(option[j]==v)option[j]=option[i];
    option[i]=v;
}

Screen screen_bounds(int screen){
    bool preview=atomic_load(&peek) && option[WIDE];
    int i=screen^(preview?0:option[SWAP]),layout=preview?0:option[LAYOUT];
    int aspect=screen?4:5;
    if(layout==2){
        int h=360-option[GAP]*12,w=h*aspect/3;
        return (Screen){640-w/2,i?720-h:0,w,h};
    }
    if(layout>=3){
        int w=240*aspect;
        return i==layout-3?(Screen){640-w/2,0,w,720}:(Screen){0};
    }
    if(i==layout){
        int h=screen?600:480,w=h*aspect/3;
        return (Screen){40,360-h/2,w,h};
    }
    int w=80*aspect;
    return (Screen){1040-w/2,240,w,240};
}
int page;
void settings_page(int d){
    page=(page+5+d)%5;
    selection=tabs[page].ids[0];
}
static int current_row(void){
    for(int i=0;i<tabs[page].count;i++)if(tabs[page].ids[i]==selection)return i;
    return 0;
}
void settings_move(int d){
    int n=tabs[page].count;
    selection=tabs[page].ids[(current_row()+n+d)%n];
}
static uint32_t *surface;
static uint32_t color(uint32_t c){
    return __builtin_bswap32(c);
}
static void box(int x,int y,int w,int h,int r,uint32_t c){
    for(int j=y<0?-y:0;j<h&&j+y<PANEL_H;j++){
        int dy=j<r?r-j:j>=h-r?j-h+r+1:0;
        int inset=0;
        while(inset<r && (r-inset)*(r-inset)+dy*dy>r*r)inset++;
        for(int i=x+inset<0?-x:inset;i<w-inset&&x+i<PANEL_W;i++)surface[(y+j)*PANEL_W+x+i]=color(c);
    }
}
#ifdef __SWITCH__
#include <switch.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GLYPH_H
static FT_Library library;
static FT_Face face;
// Outlined labels draw the same characters six times. Keep owned glyphs
// across passes and selection changes, bounded independently of menu use.
static struct { unsigned key; FT_Glyph glyph; } glyphs[512];
static FT_BitmapGlyph label_glyph(int size,unsigned char ch){
    unsigned key=(unsigned)size*256+ch;
    unsigned i=(size*71u+ch)%512;
    if(!glyphs[i].glyph || glyphs[i].key!=key){
        FT_Glyph glyph;
        if(FT_Load_Char(face,ch,FT_LOAD_RENDER) || FT_Get_Glyph(face->glyph,&glyph))return NULL;
        if(glyphs[i].glyph)FT_Done_Glyph(glyphs[i].glyph);
        glyphs[i].key=key;
        glyphs[i].glyph=glyph;
    }
    return (FT_BitmapGlyph)glyphs[i].glyph;
}
static bool shared;
void settings_open(void){
    PlFontData data;
    shared=R_SUCCEEDED(plInitialize(PlServiceType_User));
    if(shared && R_SUCCEEDED(plGetSharedFontByType(&data,PlSharedFontType_Standard)) &&
       !FT_Init_FreeType(&library))FT_New_Memory_Face(library,data.address,data.size,0,&face);
}
void settings_close(void){
    for(unsigned i=0;i<512;i++)if(glyphs[i].glyph){
        FT_Done_Glyph(glyphs[i].glyph);
        glyphs[i].glyph=NULL;
    }
    if(face)FT_Done_Face(face);
    if(library)FT_Done_FreeType(library);
    if(shared)plExit();
}
static void label(int x,int y,int size,uint32_t c,const char *s,bool center){
    if(!face)return;
    FT_Set_Pixel_Sizes(face,0,size);
    if(center){
        int w=0;
        for(const char *p=s;*p;p++){
            FT_BitmapGlyph g=label_glyph(size,*p);
            if(g)w+=g->root.advance.x>>16;
        }
        x-=w/2;
    }
    for(;*s;s++){
        FT_BitmapGlyph g=label_glyph(size,*s);
        if(!g)continue;
        for(int j=0;j<(int)g->bitmap.rows;j++)for(int i=0;i<(int)g->bitmap.width;i++){
            int u=x+g->left+i,v=y-g->top+j;
            if((unsigned)u>=PANEL_W || (unsigned)v>=PANEL_H)continue;
            int a=g->bitmap.buffer[j*g->bitmap.pitch+i];
            uint8_t *d=(uint8_t*)&surface[v*PANEL_W+u];
            for(int k=0;k<3;k++)d[k]=(d[k]*(255-a)+((c>>(24-k*8))&255)*a+127)/255;
        }
        x+=g->root.advance.x>>16;
    }
}
#else
void settings_open(void){}
void settings_close(void){}
static void label(int x,int y,int size,uint32_t c,const char *s,bool center){
    (void)x;(void)y;(void)size;(void)c;(void)s;(void)center;
}
#endif
static const uint32_t white=0xf2f7ffff,muted=0x9cadbdff,accent=0x79efd1ff;
#include "editor.inc"
static const char *value_text(int i,char *s){
    static const char *layouts[]={"Top large","Bottom large","Stacked","Top only","Bottom only"};
    static const char *corners[]={"Top left","Top right","Bottom left","Bottom right"};
    static const char *buttons[]={"Off","Right stick click","Left stick click"};
    int v=option[i];
    static const char *keys[]={"A","B","Minus","Plus","Right","Left","Up","Down","R","L","X","Y","ZR"};
    if(i>=KEY_A)return keys[v];
    if(i==WORLD_TEST && force_normal)return "Normal save locked";
    switch(i){
    case WIDE:return v==2?"All 3D scenes":v?"Maps and levels":"Off";
    case SCALE:snprintf(s,40,"%dx   %d x %d",v,400*v,240*v);return s;
    case LAYOUT:return layouts[v];
    case GAP:snprintf(s,40,"%d px",v*24);return s;
    case FILTER:return v?"Linear":"Nearest";
    case CORNER:return corners[v];
    case STICK_CYCLE:return buttons[v];
    case STEREO:return v?"Stereo":"Mono";
    case MASTER:snprintf(s,40,"%d%%",v);return s;
    default:return v?"On":"Off";
    }
}
// Match the supplied MKDS Switch overlay's geometry, palette and tab navigation.
void settings_draw(uint32_t *pixels){
    surface=pixels;
    if(menu && editor_active()){draw_editor();return;}
    if(!menu){
        char s[32];
        snprintf(s,sizeof s,"%d FPS",fps);
        box(0,0,96,32,0,0x111b2bff);
        label(48,23,19,accent,s,true);
        return;
    }
    for(int i=0;i<1280*720;i++)surface[i]=color(0x060b16bc);
    box(124,77,1032,580,25,0x090d18da);
    box(128,69,1024,578,24,0x35485fff);
    box(129,70,1022,576,23,0x111b2bff);
    label(163,138,42,white,"Settings",false);
    box(162,162,956,1,0,0x364459ff);
    box(392,187,1,381,0,0x364459ff);
    for(int i=0;i<5;i++){
        int y=199+44*i;
        if(i==page){
            box(162,y,208,40,12,0x243b4aff);
            box(162,y+10,3,20,0,accent);
        }
        label(183,y+29,22,i==page?accent:muted,tabs[i].name,false);
    }
    if(!page){
        box(176,465,180,103,9,0x536983ff);
        box(178,467,176,99,7,0x0b1322ff);
        for(int i=0;i<2;i++){
            Screen b=screen_bounds(i);
            if(selection==WIDE && option[WIDE])b=i?(Screen){0}:(Screen){0,0,PANEL_W,PANEL_H};

            if(b.w)box(179+b.x*11/80,468+b.y*11/80,b.w*11/80-2,b.h*11/80-2,0,i?0x657d94ff:accent);
        }
    }
    label(420,217,30,white,tabs[page].name,false);
    int n=tabs[page].count,start=current_row()-2;
    if(start>n-5)start=n-5;
    if(start<0)start=0;
    for(int j=start;j<n&&j<start+5;j++){
        int i=tabs[page].ids[j],y=234+(j-start)*67;
        bool on=i==selection;
        box(415,y,702,61,13,on?0x446977ff:0x202c3dff);
        box(416,y+1,700,59,12,on?0x263e4dff:0x1b2739ff);
        box(863,y+10,234,41,10,on?0x152a38ff:0x111a2aff);
        label(437,y+25,20,white,rows[i].name,false);
        label(437,y+46,15,muted,rows[i].detail,false);
        char s[40];
        const char *value=value_text(i,s);
        label(980,y+37,18,on?accent:white,value,true);
        (void)value;
        if(on){
            label(878,y+37,19,accent,"<",false);
            label(1073,y+37,19,accent,">",false);
        }
    }
    if(selection==WORLD_TEST){
        label(430,348,22,accent,test_save?"Active save   All worlds":"Active save   Normal",false);
        label(430,394,18,white,"Restart the app to change saves. Normal progress stays separate.",false);
        label(430,428,18,muted,"The test save resets every launch. normal-save.flag overrides this option.",false);
    }
    if(n>5){
        box(1126,234,3,329,0,0x364459ff);
        box(1126,234+start*329/n,3,5*329/n,0,accent);
    }
    label(565,134,21,accent,settings_in_course?"Minus   End test":"X   Level editor",true);
    if(save_error)label(790,135,18,accent,"Could not save settings",false);
    box(162,583,956,1,0,0x364459ff);
    label(163,617,19,muted,"L / R   Tabs",false);
    label(418,617,19,muted,"D-pad   Navigate",false);
    label(649,617,19,muted,"A   Change",false);
    label(907,617,19,accent,"B   Resume",false);
}

