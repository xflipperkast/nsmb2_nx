#include "course_art.h"
static uint32_t common[512*512],field[512*512],hills[2][512*256],clouds[2][128*64],
    castle[256*128],mountain[256*128],coins[2][32*512],brick[32*128],question[32*512],
    flowers[2][64*48],note[32*48],smallMario[44*56],bigMario[48*82],goomba[44*48];
static uint32_t powerIcons[6][64*64],starMedal[1024],booFace[8192],
    goldBrick[2048],longBlock[2048],buttons[3][1024],crateFace[1024],extraLife[4096];
static uint32_t desertCloud[256*64],beachHill[256*256],beachBack[128*128],
    snowLand[256*128],trees[256*256],jungleSky[256*128];
static uint32_t texCache[5][512*512],skyTexture[512*512];
static int texKey[5],skyKey=-1;
static bool browsing;
static const uint32_t *sheet_pixels(int k){
    if(k==0)return common;
    if(k==GRASS_KIT)return field;
    // Keep active banks resident while browsing a different tileset.
    int i=browsing||(mode==PICKER&&tab==KIT_TAB&&sheet==k)?4:sheets[k].bank;
    if(texKey[i]!=k){
        FILE *f=fopen(ROOT "NSMB2-EUR.cxi","rb");
        if(!f)return field;
        bool ok=unpack_sheet(f,sheets[k].tex,texCache[i],512,512);
        fclose(f);if(!ok)return field;
        texKey[i]=k;
    }
    return texCache[i];
}
static bool load_sky(int i){
    if(skyKey==i)return true;
    FILE *f=fopen(ROOT "NSMB2-EUR.cxi","rb");
    if(!f)return false;
    const Theme *t=themes+i;
    bool ok=unpack_texture(f,t->tex,skyTexture,t->w,t->h,t->format==13);
    fclose(f);skyKey=ok?i:-1;return ok;
}
static bool load_art(void){
    if(art)return true;
    FILE *f=fopen(ROOT "NSMB2-EUR.cxi","rb");
    if(!f)return false;
    bool ok=index_objects(f)&&
        unpack_sheet(f,0x336a8a0,desertCloud,256,64)&&
        unpack_sheet(f,0x2782020,beachHill,256,256)&&
        unpack_sheet(f,0x277a020,beachBack,128,128)&&
        unpack_sheet(f,0x3455c20,snowLand,256,128)&&
        unpack_sheet(f,0x26b6620,trees,256,256)&&
        unpack_sheet(f,0x2676620,jungleSky,256,128)&&
        unpack_sheet(f,0x865c00,starMedal,32,32)&&
        unpack_texture(f,0x970040,booFace,128,64,false)&&
        unpack_texture(f,0x4df86a0,goldBrick,64,32,false)&&
        unpack_texture(f,0x4e183a0,longBlock,64,32,false)&&
        unpack_texture(f,0x53bb020,buttons[0],32,32,false)&&
        unpack_texture(f,0x53bae20,buttons[1],32,32,false)&&
        unpack_texture(f,0x53bac20,buttons[2],32,32,false)&&
        unpack_sheet(f,0x4eb4320,crateFace,32,32)&&
        stock_icon(f,0xa54530,powerIcons[0])&&stock_icon(f,0xa51430,powerIcons[1])&&
        stock_icon(f,0xa565b0,powerIcons[2])&&unpack_sheet(f,0xa534b0,powerIcons[3],64,64)&&
        stock_icon(f,0xa58630,powerIcons[4])&&stock_icon(f,0xa4d130,powerIcons[5])&&
        unpack_sheet(f,0x13f87970,common,512,512) &&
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
    for(int i=0;i<4096;i++){
        uint32_t p=powerIcons[0][i];
        extraLife[i]=(p&255)>((p>>8)&255)+90?
            (p&0xffff0000)|((p&255)<<8)|((p>>8)&255):p;
    }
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
// Compose outdoor layers from individual texture regions. A texture can
// contain several depth layers and padding, especially on the desert sheet.
static void outdoors(int theme,int x,int y,int w,int h){
    // Transparent sky pixels must never inherit the previous picker page.
    box(x,y,w,h,0,0x75bbedff);
    if(theme==3){
        sprite(desertCloud,256,0,0,256,64,x,y+h/12,w,h/4);
        sprite(skyTexture,512,0,0,512,84,x,y+h*3/8,w,h*5/8);
        sprite(skyTexture,512,0,112,512,53,x,y+h*3/5,w,h*2/5);
    }else if(theme==4){
        sprite(beachBack,128,0,0,128,128,x,y,w,h);
        sprite(skyTexture,128,0,0,128,256,x+w/16,y+h/5,w/3,h*4/5);
        sprite(beachHill,256,0,0,256,256,x+w/3,y+h/12,w/2,h*11/12);
    }else if(theme==5){
        sprite(jungleSky,256,0,0,256,128,x,y,w,h);
        sprite(trees,256,0,0,256,256,x,y+h/8,w/2,h*7/8);
        sprite(trees,256,0,0,256,256,x+w/2,y,w/2,h);
    }else{
        sprite(snowLand,256,0,0,256,128,x,y,w,h);
        for(int i=0;i<2;i++)sprite(skyTexture,256,0,0,256,246,x+i*w/2,y+h/7,w/2,h*6/7);
        sprite(snowLand,256,0,69,256,52,x,y+h*4/5,w,h/5);
    }
}
static void compose_sky(int theme,int camera){
    if(theme>=3&&theme<=6&&load_sky(theme)){outdoors(theme,0,80,1280,640);return;}
    if(theme>=3&&load_sky(theme)){
        const Theme *t=themes+theme;
        for(int y=80;y<720;y++){
            int v=(y-80)*t->h/640;
            for(int x=0;x<1280;x++){
                int u=x*t->w/1280;
                uint32_t c=skyTexture[v*t->w+u];
                surface[y*1280+x]=(c>>24)>96?c|0xff000000:color(0x638cc0ff);
            }
        }
        return;
    }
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

    if(loaded!=theme){
        if(load_scenery(theme))draw_scenery(0,80,1280,640);else compose_sky(theme,0);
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
static void tile_sample(int k,int i,int x,int y,int w,int h){
    if(!k&&i<13){
        // The common sheet reserves the first cells for invisible markers.
        box(x+2,y+2,w-4,h-4,5,0x4871a6ff);
        box(x+4,y+4,w-8,h-8,4,0xbad8faff);
        char tag[16];snprintf(tag,sizeof tag,"%d",i);
        label(x+w/2,y+2*h/3,h/3,0x143155ff,tag,true);
        return;
    }
    ObjectInfo o=objects[k][i];
    int s=w/o.w<h/o.h?w/o.w:h/o.h;
    const uint32_t *pixels=sheet_pixels(k);
    x+=(w-s*o.w)/2;y+=(h-s*o.h)/2;
    for(int j=0;j<o.h;j++)for(int a=0;a<o.w;a++){
        int tile=cells[o.start+j*o.w+a];
        sprite(pixels,512,tile%21*24+2,tile/21*24+2,20,20,x+a*s,y+j*s,s,s);
    }
}
#include "course_icons.inc"
static int shownKit;
static void part(int t,int x,int y,int s,int frame){
    if(t>=256){if(x<0||x+s>1280||y<0||y+s>720)return;tile_sample(kit_id(t),t&255,x,y,s,s);return;}
    if(t>=15&&(x<0||x+s>1280||y<0||y+s>720))return;
    if(t>=15&&t<=22){
        int p=t<21?t-15:0;
        sprite(t==22?extraLife:powerIcons[p],64,0,0,64,64,x,y,s,s);
        if(t==21){box(x,y+s-16,s,16,5,0xd64631ff);label(x+s/2,y+s-3,13,white,"BIG",true);}
        return;
    }
    if(t>=15){
        int type=parts[t].actor;
        if(t==23){sprite(starMedal,32,0,0,32,32,x,y,s,s);return;}
        if(t==26||t==27){
            box(x,y,s,s,s/2,0x243451ff);
            box(x+3,y+3,s-6,s-6,s/2-3,white);
            box(x+s/2-2,y+s/6,4,s/3,1,0x142946ff);
            box(x+s/2-2,y+s/2-2,s/3,4,1,0x142946ff);
            label(x+s/2,y+s*4/5,s/4,0xc5332eff,t==26?"+50":"+10",true);return;
        }
        if(t==31){sprite(goldBrick,64,0,0,32,32,x,y,s,s);return;}
        if(t==32||t==34||t==36){
            part(QUESTION,x,y,s,0);
            if(t!=32)part(t==34?15:COIN,x+s/2,y+s/2,s/2,0);
            return;
        }
        if(t==33){part(22,x,y,s,0);return;}
        if(t==35){sprite(common,512,434,2,20,20,x,y,s,s);return;}
        if(t==37){sprite(longBlock,64,0,0,64,32,x,y+s/4,s,s/2);return;}
        if(type==114){sprite(crateFace,32,0,0,32,32,x,y,s,s);return;}
        if(type>=221&&type<=226){
            int p=(225-type+1)/2;
            if(type%2==0)part(BRICK,x,y,s,0);
            else box(x,y,s,s,s/3,0x163154ff);
            int pad=s/6;
            sprite(buttons[p],32,0,0,32,32,x+pad,y+pad,s-pad*2,s-pad*2);return;
        }
        if(type==228||type==229){
            box(x,y,s,s,s/2,white);
            sprite(booFace,128,32,0,64,64,x,y,s,s);return;
        }
        if(type>=136&&type<=138){
            int pad=type==137?s/5:0;
            part(WALKER,x+pad,y+2*pad,s-2*pad,0);
            if(type!=137){box(x,y,s,12,4,white);label(x+s/2,y+11,11,0x163154ff,type==136?"Bone":"Wing",true);}
            return;
        }
        if(t==24||t==25||t==28||t==29||t==30){
            if(t==24||t==25){
                sprite(coins[t==24],32,2,2,20,20,x,y,s,s);
                box(x+s/3,y+s/4,s/3,s/2,s/6,0x294465ff);
            }else if(t==28){
                box(x,y,s,s,s/2,0x6ab7ebff);
                box(x+2,y+2,s-4,s-4,s/2-2,0xc0eaffff);
                part(COIN,x+s/5,y+s/5,s*3/5,0);
            }else{
                part(COIN,x,y+s/4,s/3,0);
                part(COIN,x+s/3,y,s/3,0);
                part(COIN,x+2*s/3,y+s/4,s/3,0);
                part(t==29?COIN:135,x+s/4,y+s/2,s/2,0);
            }
            return;
        }
        if(x<0||x+s>1280||y<0||y+s>720)return;
        glyph_part(t,x,y,s);
        return;
    }
    switch(t){
    case AIR:
        box(x+3,y+s/3,s-6,s/2,6,0xf97377ff);box(x+s/2,y+s/3,s/2-3,s/2,5,0xbbe2f6ff);break;
    case TURF:if(use_stone_floor(shownKit))part(STONE,x,y,s,0);else tile_sample(shownKit,0,x,y,s,s);break;
    case COIN:case STAR:sprite(coins[t==STAR],32,2,2+24*((frame/5)%16),20,20,x,y,s,s);break;
    case BRICK:sprite(brick,32,2,2,20,20,x,y,s,s);break;
    case QUESTION:case POWER:
        sprite(question,32,2,2+24*((frame/6)%16),20,20,x,y,s,s);
        if(t==POWER && x>=0 && x+s<=1280){box(x+s-14,y,14,14,7,0xff4454ff);label(x+s-7,y+12,14,white,"+",true);}
        break;
    case GOOMBA_STACK:case WALKER:
        sprite(goomba,44,0,0,44,48,x,y,s,s);
        if(t==GOOMBA_STACK)sprite(goomba,44,0,0,44,48,x,y-s,s,s);
        break;
    case PIPE:sprite(common,512,266,98,44,44,x,y,s,s);break;
    case STONE:sprite(common,512,74,26,20,20,x,y,s,s);break;
    case SPRING:sprite(note,32,2,2,20,20,x,y,s,s);break;
    case FLOWER:case BUSH:sprite(flowers[t==BUSH],64,2,2,44,44,x,y-s/2,s*3/2,s*3/2);break;
    case FENCE:sprite(field,512,76,170,40,20,x,y,s,s);break;
    }
}
static void flag(int x){
    if(x<8||x>=1266)return;
    box(x,206,7,434,2,0xf6feffff);
    box(x-6,195,19,19,9,0xffce23ff);
    sprite(castle,256,181,0,75,60,x-90,216,96,76);
    part(BRICK,x-17,600,40,0);
}
static void scene(void){
    const Course *c=&draft;
    shownKit=themes[c->theme].ground;
    for(int j=0;j<EH;j++)for(int x=8;x<c->width-19;x++){
        int id=course_cell(c,x,j);
        if(id>=256&&sheets[kit_id(id)].bank==1)shownKit=kit_id(id);
    }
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
    for(int j=0;j<EH;j++)for(int i=camera/40-14;i<=camera/40+VIEW;i++){
        int t=course_cell(c,i,j),x=i*40-camera,y=80+j*40;
        if(tower_cell(c,i,j))t=WALKER;
        if(!t||t==PIPE)continue;
        if(t>=256){
            ObjectInfo o=objects[kit_id(t)][t&255];
            if(x+o.w*40>0&&x<1280)tile_sample(kit_id(t),t&255,x,y,o.w*40,o.h*40);
        }else if(t==TURF&&!use_stone_floor(shownKit)&&course_cell(c,i,j-1)==TURF)tile_sample(shownKit,1,x,y,40,40);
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
        if(!course_cell(c,cx,cy)&&!tower_cell(c,cx,cy)){
            if(tool>=256){
                ObjectInfo o=objects[kit_id(tool)][tool&255];
                browsing=true;tile_sample(kit_id(tool),tool&255,x+3,y+3,o.w*40-6,o.h*40-6);browsing=false;
            }else part(tool,x+6,y+6,28,0);
        }
    }
}
static void swatch(int i,int x,int y);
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
            snprintf(s,sizeof s,"%s    %d tiles    %d s",themes[c->theme].name,c->width,c->seconds50*50);
            label(x+206,y+37,16,white,s,true);
            swatch(c->theme,x+12,y+52);
            sprite(&samples[c->theme][0][0],172,0,0,172,68,x+12,y+52,342,86);
            for(int j=0;j<EH;j++)for(int k=0;k<c->width;k++){
                int t=course_cell(c,k,j);
                if(t)box(x+12+k*342/c->width,y+58+j*5,342/c->width+1,5,0,t<HOT?ink[t]:0xfac845ff);
            }
        }else label(x+183,y+90,22,on?white:muted,state[i]?"Unavailable":"+   New course",true);
    }
    label(64,666,21,white,mode==COPY_TO?"A   Save copy       B   Back":"A   Create or edit       +   Play saved course       B   Settings",false);
    label(1090,666,20,muted,"99 independent slots",true);
}
#include "course_picker.inc"
// The toolbar can contain several sheets from the same bank. Keep the
// small rendered icons, so scrolling never reopens every old sheet.
static void hot_tile(int slot,int id,int x,int y){
    static uint32_t icons[HOT][40*40];
    static int keys[HOT];
    if(keys[slot]!=id){
        uint32_t *temp=surface;
        static uint32_t scratch[40*1280];
        memset(scratch,0,sizeof scratch);
        surface=scratch;browsing=true;
        tile_sample(kit_id(id),id&255,0,0,40,40);
        browsing=false;surface=temp;
        for(int j=0;j<40;j++)memcpy(icons[slot]+40*j,scratch+j*1280,40*4);
        keys[slot]=id;
    }
    sprite(icons[slot],40,0,0,40,40,x,y,40,40);
}
static void draw_editor(void){
    if(mode==PICKER){draw_palette();return;}
    if(mode==LIBRARY||mode==COPY_TO){
        box(0,0,1280,720,0,0x101a2bff);
        draw_library();return;
    }
    scene();
    char s[144];
    box(0,0,1280,80,0,0x72b5edff);
    box(0,0,1280,5,0,0xa7d8ffff);
    {
        const uint32_t navy=0x143155ff;
        box(10,12,146,60,12,0x386eadff);
        box(10,9,146,58,12,0xfffcf0ff);
        const char *theme=themes[draft.theme].name;
        label(83,34,strlen(theme)>12?14:18,navy,theme,true);
        label(83,56,14,0x2662a3ff,"X + L / R",true);
        for(int i=0;i<HOT;i++){
            int x=164+i*60;
            box(x,14,56,60,10,0x386eadff);
            box(x,10,56,60,10,i==hotIndex?0xffad00ff:0xd9f2ffff);
            box(x+3,13,50,54,8,i==hotIndex?0xffe965ff:0xfffef8ff);
            if(hot[i]>=256)hot_tile(i,hot[i],x+8,20);
            else if(hot[i]==GOOMBA_STACK)part(hot[i],x+17,40,22,0);
            else if(hot[i]==FLOWER||hot[i]==BUSH)part(hot[i],x+8,34,26,0);
            else part(hot[i],x+8,20,40,0);
        }
        box(1070,15,86,58,12,0x386eadff);
        box(1164,15,104,58,12,0xc17b18ff);
        box(1070,11,86,58,12,0xeaf4ffff);
        box(1164,11,104,58,12,0xffcf38ff);
        label(1113,47,19,0x193259ff,"X Parts",true);
        label(1216,48,21,0x193259ff,"+ Play",true);
        int bar=cy<2?655:89;
        box(12,bar,416,42,12,0xfffcf0ff);
        snprintf(s,sizeof s,"%02d%s    L/R  %s    %d/%d    %ds",slot+1,dirty?" *":"",part_name(tool),cx+1,draft.width,draft.seconds50*50);
        label(220,bar+28,16,navy,s,true);
        box(437,bar,831,42,12,notice?0xffdb56ff:0x173d67ff);
        label(852,bar+27,16,notice?navy:white,notice?notice:"A  Draw    Y  Erase    ZL / ZR  Undo / redo    -  Save    X + -  Copy    B  Back",true);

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
