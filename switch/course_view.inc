#include "course_art.h"
static uint32_t common[512*512],field[512*512],hills[2][512*256],clouds[2][128*64],
    castle[256*128],mountain[256*128],coins[2][32*512],brick[32*128],question[32*512],
    flowers[2][64*48],note[32*48],smallMario[44*56],bigMario[48*82],goomba[44*48];
static const char *themes[]={"Castle hills","Grassland","Night sky"};
static bool load_art(void){
    if(art)return true;
    FILE *f=fopen(ROOT "NSMB2-EUR.cxi","rb");
    if(!f)return false;
    bool ok=unpack_sheet(f,0x13f87970,common,512,512) &&
        unpack_sheet(f,0x14520050,field,512,512) &&
        unpack_sheet(f,0x2e2c6a0,hills[0],512,256) &&
        unpack_sheet(f,0x3080ca0,hills[1],512,256) &&
        unpack_sheet(f,0x2e596a0,clouds[0],128,64) &&
        unpack_sheet(f,0x307cca0,clouds[1],128,64) &&
        unpack_sheet(f,0x2e1c6a0,castle,256,128) &&
        unpack_sheet(f,0x2e9d6a0,mountain,256,128) &&
        unpack_sheet(f,0x13f72420,coins[0],32,512) &&
        unpack_sheet(f,0x13f6a320,coins[1],32,512) &&
        unpack_sheet(f,0x13f868f0,brick,32,128) &&
        unpack_sheet(f,0x13f7d370,question,32,512) &&
        unpack_sheet(f,0x144fec00,flowers[0],64,48) &&
        unpack_sheet(f,0x1450ffd0,flowers[1],64,48) &&
        unpack_sheet(f,0x14560440,note,32,48);
    fclose(f);
    if(!ok)return false;
    f=fopen(ROOT "actors.n2a","rb");
    if(!f)return false;
    art=fread(smallMario,sizeof smallMario,1,f)==1 && fread(bigMario,sizeof bigMario,1,f)==1 &&
        fread(goomba,sizeof goomba,1,f)==1 && fgetc(f)==EOF;
    fclose(f);
    return art;
}
static void sprite(const uint32_t *src,int pitch,int u,int v,int w,int h,int x,int y,int dw,int dh){
    if(x>=1280||x+dw<=0||y>=720||y+dh<=0||dw<=0||dh<=0)return;
    for(int j=y<0?-y:0;j<dh&&j+y<720;j++){
        const uint32_t *row=src+(v+j*h/dh)*pitch+u;
        uint32_t *dest=surface+(y+j)*1280;
        for(int i=x<0?-x:0;i<dw&&i+x<1280;i++){
            uint32_t c=row[i*w/dw];
            if(c>>24>=112)dest[x+i]=c|0xff000000;
        }
    }
}
static void compose_sky(int theme,int camera){
    int n=theme==2;
    uint32_t *land=hills[n];
    int shift=camera/6%1280;
    for(int j=80;j<720;j++){
        int sy=j<460?(j-80)*70/380:70+(j-460)*44/260;
        uint32_t *p=surface+1280*j;
        for(int i=0;i<1280;i++)p[i]=land[sy*512+((i+shift)%1280)*512/1280]|0xff000000;
    }
    if(!n){
        for(int i=-1;i<6;i++){
            int idx=(i+5)%4,h=460-idx*54;
            sprite(mountain,256,idx*64,0,64,128,i*322-70-camera/4%1288,600-h,256,h);
        }
        if(!theme)sprite(castle,256,0,0,179,116,44-camera/4,288,480,310);
    }
    for(int i=0;i<5;i++)
        sprite(clouds[n],128,0,0,128,64,i*381-camera/8%381,112+(i%3)*53,246,123);
    for(int i=0;i<=2;i++){
        int x=i*1024-camera/3%1024;
        sprite(land,512,0,120,512,90,x,473,1024,180);
        sprite(land,512,0,211,512,42,x,560,1024,84);
    }
}
// Build the scenery once per theme. The foreground and playfield use
// separate scroll rates. Mirror at the far edge to keep the seam continuous.
static void background(int theme,int camera){
    static uint32_t backdrop[640][1280];
    static int loaded=-1;
    if(loaded!=theme){
        compose_sky(theme,0);
        memcpy(backdrop,surface+80*1280,sizeof backdrop);
        loaded=theme;
    }
    int offset=camera/5;
    for(int y=0;y<640;y++){
        uint32_t *dst=surface+(80+y)*1280;
        const uint32_t *row=backdrop[y];
        memcpy(dst,row+offset,(1280-offset)*4);
        for(int i=0;i<offset;i++)dst[1280-offset+i]=row[1279-i];
    }
}
static void actor(int x,int feet,int s,bool big,bool flip){
    int w=big?s*6/5:s,h=big?s*2:s*5/4;
    int pitch=big?48:44;
    sprite(big?bigMario:smallMario,pitch,flip?pitch-1:0,0,flip?-pitch:pitch,big?82:56,x-w/2,feet-h,w,h);
}
static void part(int t,int x,int y,int s,int frame){
    switch(t){
    case AIR:
        box(x+3,y+s/3,s-6,s/2,6,0xf97377ff);box(x+s/2,y+s/3,s/2-3,s/2,5,0xbbe2f6ff);break;
    case TURF:sprite(field,512,26,2,20,20,x,y,s,s);break;
    case COIN:case STAR:sprite(coins[t==STAR],32,2,2+24*((frame/5)%16),20,20,x,y,s,s);break;
    case BRICK:sprite(brick,32,2,2,20,20,x,y,s,s);break;
    case QUESTION:case POWER:
        sprite(question,32,2,2+24*((frame/6)%16),20,20,x,y,s,s);
        if(t==POWER && x>=0 && x+s<=1280){box(x+s-14,y,14,14,7,0xff4454ff);label(x+s-7,y+12,14,white,"+",true);}
        break;
    case TURTLE:case WALKER:
        sprite(goomba,44,0,0,44,48,x,y,s,s);
        if(t==TURTLE)sprite(goomba,44,0,0,44,48,x,y-s,s,s);
        break;
    case PIPE:sprite(common,512,266,98,44,44,x,y,s,s);break;
    case STONE:sprite(common,512,74,26,20,20,x,y,s,s);break;
    case SPRING:sprite(note,32,2,2,20,20,x,y,s,s);break;
    case FLOWER:case BUSH:sprite(flowers[t==BUSH],64,2,2,44,44,x,y-s/2,s*3/2,s*3/2);break;
    case FENCE:sprite(field,512,76,170,40,20,x,y,s,s);break;
    }
}
static void flag(int x){
    if(x<8||x>=1270)return;
    box(x,206,7,434,2,0xf6feffff);
    box(x-6,195,19,19,9,0xffce23ff);
    sprite(castle,256,181,0,75,60,x-90,216,96,76);
    part(BRICK,x-17,600,40,0);
}
static void scene(void){
    const Course *c=&draft;
    int camera=scroll*40;
    if(camera<0)camera=0;
    if(camera>(c->width-VIEW)*40)camera=(c->width-VIEW)*40;
    background(c->theme,camera);
    {
        for(int y=80;y<720;y++)for(int x=0;x<1280;x+=y%40?40:1){
            uint32_t *p=surface+y*1280+x;
            *p=((*p>>1)&0x7f7f7f)+0xff3e5466;
        }
    }
    for(int j=0;j<EH;j++)for(int i=camera/40-2;i<=camera/40+VIEW;i++){
        int t=course_cell(c,i,j),x=i*40-camera,y=80+j*40;
        if(!t||t==PIPE)continue;
        if(t==TURF&&course_cell(c,i,j-1)==TURF)sprite(field,512,146,2,20,20,x,y,40,40);
        else part(t,x,y,40,0);
    }
    for(int i=camera/40-2;i<=camera/40+VIEW;i++)for(int j=0;j<EH;j++)
        if(course_cell(&draft,i,j)==PIPE){
            int x=i*40-camera,y=80+j*40;
            for(int z=y+40;z<640;z+=40)sprite(common,512,266,122,44,20,x,z,80,40);
            sprite(common,512,266,98,44,20,x,y,80,40);
        }
    flag((c->width-17)*40-camera);
    {
        actor(200-camera,640,40,false,false);
        int x=cx*40-camera,y=80+cy*40;
        box(x,y,40,4,0,white);box(x,y+36,40,4,0,white);
        box(x,y,4,40,0,white);box(x+36,y,4,40,0,white);
        if(!course_cell(c,cx,cy))part(tool,x+6,y+6,28,0);
    }
}
static void draw_library(void){
    char s[120];
    label(64,65,36,white,mode==COPY_TO?"Copy to empty slot":"Custom levels",false);
    snprintf(s,sizeof s,"L     Page  %02d / 11     R",slot/9+1);label(1080,59,21,accent,s,true);
    if(notice)label(670,60,20,accent,notice,true);
    for(int i=0;i<9;i++){
        int x=64+(i%3)*384,y=104+(i/3)*170;
        bool on=i==slot%9;
        box(x,y,366,151,16,on?0xffd843ff:0x344962ff);
        box(x+3,y+3,360,145,14,on?0x203e50ff:0x18263aff);
        snprintf(s,sizeof s,"%02d",slot/9*9+i+1);
        label(x+22,y+39,24,on?0xffd843ff:white,s,false);
        if(state[i]>0 && art){
            const Course *c=card+i;
            snprintf(s,sizeof s,"%s    %d tiles    %d s",themes[c->theme],c->width,c->seconds50*50);
            label(x+206,y+37,16,white,s,true);
            sprite(hills[c->theme==2],512,0,0,512,100,x+12,y+52,342,86);
            for(int j=0;j<EH;j++)for(int k=0;k<c->width;k++){
                int t=course_cell(c,k,j);
                if(t)box(x+12+k*342/c->width,y+58+j*5,342/c->width+1,5,0,ink[t]);
            }
        }else label(x+183,y+90,22,on?white:muted,state[i]?"Unavailable":"+   New course",true);
    }
    label(64,666,21,white,mode==COPY_TO?"A   Save copy       B   Back":"A   Create or edit       +   Play saved course       B   Settings",false);
    label(1090,666,20,muted,"99 independent slots",true);
}
static void draw_editor(void){
    if(mode==LIBRARY||mode==COPY_TO){
        box(0,0,1280,720,0,0x101a2bff);
        draw_library();return;
    }
    scene();
    char s[144];
    box(0,0,1280,80,0,0x193259ff);
    {
        label(82,34,21,white,themes[draft.theme],true);
        label(82,58,14,accent,"X + L / R",true);
        for(int i=0;i<PARTS;i++){
            int x=164+i*60;
            box(x,10,56,60,10,i==tool?0xffce32ff:0x84a8cbff);
            box(x+3,13,50,54,8,i==tool?0xffec93ff:0xf4faffff);
            if(i==TURTLE)part(i,x+17,40,22,0);
            else if(i==FLOWER||i==BUSH)part(i,x+8,34,26,0);
            else part(i,x+8,20,40,0);
        }
        box(1070,11,86,58,12,0xeaf4ffff);
        box(1164,11,104,58,12,0xffcf38ff);
        label(1113,47,19,0x193259ff,"- Save",true);
        label(1216,48,21,0x193259ff,"+ Play",true);
        int bar=cy<2?655:89;
        box(12,bar,416,42,12,0x183154ff);
        snprintf(s,sizeof s,"%02d%s    L/R  %s    %d/%d    %ds",slot+1,dirty?" *":"",partNames[tool],cx+1,draft.width,draft.seconds50*50);
        label(220,bar+28,18,white,s,true);
        box(437,bar,831,42,12,0x183154ff);
        label(852,bar+27,16,white,notice?notice:"A  Draw    Y  Erase    ZL / ZR  Undo / redo    Sticks  Size / time    X + -  Copy    B  Back",true);

    }
    if(mode==DISCARD){
        box(150,236,980,240,20,0xffd641ff);
        box(153,239,974,234,18,0x142946ff);
        label(640,307,31,white,"Save changes?",true);
        label(640,386,21,accent,"A   Save        X   Discard        B   Keep editing",true);
    }
}
void course_loading(uint32_t *pixels,int number){
    surface=pixels;
    if(load_art()){
        scene();
        box(0,0,1280,80,0,0x142946ff);
        box(298,233,684,224,22,0x142946ff);
    }else box(0,0,1280,720,0,0x142946ff);
    char text[64];snprintf(text,sizeof text,"Custom course  %02d",number);
    label(640,329,46,white,text,true);
    label(640,399,24,accent,"Loading course...",true);
    label(640,50,20,white,"Minus   Return to editor",true);
}
