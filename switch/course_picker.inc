// Each theme thumbnail is decoded once from the game's environment texture.


static void swatch(int i,int x,int y){
    if(!sampledTheme[i]&&load_scenery(i)){
        draw_scenery(x,y,172,68);
        for(int j=0;j<68;j++)memcpy(samples[i][j],surface+(y+j)*1280+x,172*4);
        sampledTheme[i]=true;return;
    }
    if(!sampledTheme[i]&&load_sky(i)){
        const Theme *t=themes+i;
        if(i>=3&&i<=6){
            outdoors(i,x,y,172,68);
            for(int j=0;j<68;j++)memcpy(samples[i][j],surface+(y+j)*1280+x,172*4);
            sampledTheme[i]=true;return;
        }
        for(int v=0;v<68;v++)for(int u=0;u<172;u++){
            uint32_t c=skyTexture[(v*t->h/68)*t->w+u*t->w/172];
            samples[i][v][u]=(c>>24)>96?c|0xff000000:color(0x739bbcff);
        }
        sampledTheme[i]=true;
    }
    for(int v=0;v<68;v++)memcpy(surface+(y+v)*1280+x,samples[i][v],172*4);
}
static void draw_palette(void){
    int n=pick_count(),start=pick/PAGE_SIZE*PAGE_SIZE;
    const uint32_t navy=0x143155ff,yellow=0xffce36ff;
    box(0,0,1280,720,0,0x173961ff);
    for(int j=0;j<20;j++)for(int i=0;i<36;i++)if((i+j)%2==0)
        box(i*36,j*36,i==35?20:36,36,0,0x1b406cff);
    box(0,0,1280,72,0,navy);
    char heading[80];
    snprintf(heading,sizeof heading,"%s   /   Terrain",themes[draft.theme].name);
    const char *title=tab!=KIT_TAB?"Course parts":sheet==AUTO_TERRAIN?heading:
        sheet==ALL_SETS?"All sets   /   Advanced":kit_name(sheet);
    label(38,48,strlen(title)>20?24:32,white,title,false);
    char text[96];
    snprintf(text,sizeof text,"%d / %d",pick+1,n);
    label(740,46,22,white,text,true);
    snprintf(text,sizeof text,"ZL     %d / %d     ZR",1+pick/PAGE_SIZE,(n+23)/24);
    box(948,12,298,48,14,0x2d537bff);
    label(1097,45,21,yellow,text,true);
    for(int i=0;i<CATEGORY_COUNT;i++){
        int x=32+152*i;
        box(x,81,146,50,12,i==tab?yellow:0x295581ff);
        label(x+73,114,19,i==tab?navy:white,categories[i].name,true);
    }
    for(int i=0;i<PAGE_SIZE&&start+i<n;i++){
        int x=34+i%6*202,y=145+i/6*123,t=start+i;
        bool active=pick==t;
        box(x,y+5,192,111,12,0x0d2b4dff);
        box(x,y,192,111,12,active?yellow:0x98c6e8ff);
        box(x+4,y+4,184,103,10,active?0xffefb4ff:0xeff8ffff);
        const char *name=text;
        if(tab==THEME_TAB){
            swatch(t,x+10,y+8);name=themes[t].name;
        }else if(tab==KIT_TAB){
            if(sheet==ALL_SETS){
                const Sheet *kit=sheets+t;
                snprintf(text,sizeof text,"%s",kit_name(t));
                static const char *bank[]={"Core","Main","Extra 1","Extra 2"};
                box(x+14,y+13,164,50,9,0x286391ff);
                char s[44];snprintf(s,sizeof s,"%s    %d",bank[kit->bank],kit->count);
                label(x+96,y+46,19,white,s,true);
            }else if(sheet==AUTO_TERRAIN&&terrain[t]==TURF){
                int k=themes[draft.theme].ground;
                if(use_stone_floor(k))part(STONE,x+64,y+9,64,0);
                else tile_sample(k,0,x+64,y+9,64,64);
                name="Ground";
            }else{
                int id=sheet==AUTO_TERRAIN?terrain[t]:object_id(sheet,t);
                int k=kit_id(id);
                t=id&255;
                ObjectInfo info=objects[k][t];
                tile_sample(k,t,x+64,y+9,64,64);
                const char *kind="";
                if(!k){
                    if(t<13)kind="Marker";
                    else if(t==13||t==14)kind="Coin";
                    else if(t>=16&&t<30)kind="Brick";
                    else if(t>=30&&t<=40)kind="? block";
                    else if(t>=75&&t<=104)kind="Pipe";
                    else if(t>=111&&t<=140)kind="Pipe";
                }
                if(sheet==AUTO_TERRAIN){
                    if(!*kind)kind=!k?"Block":sheets[k].bank==1?"Terrain":"Scenery";
                    snprintf(text,sizeof text,"%s   %d x %d",kind,info.w,info.h);
                }else snprintf(text,sizeof text,"#%03d  %s  %d x %d",t,kind,info.w,info.h);
            }
        }else{
            int id=categories[tab].first+t;
            name=part_name(id);
            if(id==GOOMBA_STACK)part(id,x+80,y+41,32,0);
            else if(id==FLOWER||id==BUSH)part(id,x+64,y+30,42,0);
            else part(id,x+65,y+10,62,0);
        }
        label(x+96,y+99,strlen(name)>14?15:18,navy,name,true);
    }
    box(0,645,1280,75,0,navy);
    if(tab==KIT_TAB&&sheet>=0&&sheets[sheet].bank==1)
        label(42,692,17,yellow,use_stone_floor(sheet)?"This set uses a stone floor":"This set changes the ground",false);
    else label(42,692,20,white,"L / R   Categories",false);
    if(tab==KIT_TAB)label(400,692,20,white,sheet==AUTO_TERRAIN?"Y   All sets":"Y   Theme terrain",false);
    else label(400,692,20,white,tab==THEME_TAB?"Y   Render preview":"D-pad   Browse",false);
    label(766,692,20,yellow,"A   Choose",false);
    label(1100,692,20,white,"B   Back",false);
}
