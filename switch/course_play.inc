// The playtest process owns two independent course streams. No standard
// level filename or RomFS offset is substituted. EU course data is little endian.
// The old reserved byte selects advanced overrides by bank. In auto mode
// retain incompatible objects in the saved grid and resolve them only here.
static int visible_part(const Course *c,int id){
    if(id<256)return fits_theme(id,c->theme)?id:AIR;
    int k=kit_id(id),bank=sheets[k].bank;
    if(!bank)return id;
    bool manual=(c->manual&(1<<bank))!=0;
    if(fits_theme(id,c->theme)!=manual)return id;
    ObjectInfo o=objects[k][id&255];
    return bank==1&&o.w==1&&o.h==1?STONE:AIR;
}
static const char *theme_notice(const Course *c){
    int blocks=0,hidden=0;
    for(int y=0;y<EH;y++)for(int x=8;x<c->width-19;x++){
        int id=c->tiles[y][x],shown=visible_part(c,id);
        if(id!=shown){if(shown==STONE)blocks++;else hidden++;}
    }
    if(!blocks&&!hidden)return NULL;
    static char msg[110];
    snprintf(msg,sizeof msg,"Other themes    %d shown as stone    %d hidden    Originals kept",blocks,hidden);
    return msg;
}
static int course_cell(const Course *c,int x,int y){
    if(y<0||y>=EH||x<0||x>=c->width)return AIR;
    if(x<8||x>=c->width-19)return y>=14?TURF:AIR;
    return visible_part(c,c->tiles[y][x]);
}
// A stack paints its anchor and the empty cell directly above. Combine
// overlapping brush strokes once so the canvas and native actors agree.
static bool tower_cell(const Course *c,int x,int y){
    if(y<0||y>=EH)return false;
    int id=course_cell(c,x,y);
    return id==GOOMBA_STACK||(id==AIR&&course_cell(c,x,y+1)==GOOMBA_STACK);
}
// Actor 139 supports at most eight Goombas. Pack each column bottom up.
// A lone visible cell uses the regular walker, including at the top edge.
static void build_towers(const Course *c,uint8_t heights[EH][EW]){
    for(int x=8;x<c->width-19;x++){
        int y=EH-1;
        while(y>=0){
            if(!tower_cell(c,x,y)){y--;continue;}
            int base=y;
            while(base-y<8&&tower_cell(c,x,y))y--;
            heights[base][x]=base-y;
        }
    }
}
static void put16(uint8_t *p,unsigned n){p[0]=n;p[1]=n>>8;}
static void put32(uint8_t *p,unsigned n){put16(p,n);put16(p+2,n>>16);}
// One actor per cell, plus the goal, an implicit ring, a Mega loader
// and up to 44 pickup controllers. Leave space for every resource ID.
enum { ACTOR_CAP=EW*EH+47 };
_Static_assert(396+24*ACTOR_CAP+4+326*4+28+12+40<=COURSE_LAYER-COURSE_BIN,
               "Course stream exceeds the guest reservation");
static uint8_t course_bin[COURSE_LAYER-COURSE_BIN],course_layer[16*(EW*EH+1)+2];
static int layer_size;
static const char *compile_course(const Course *c){
    if(!valid_course(c))return "Invalid course";
    // Resolve the four native tileset banks. Explicit objects override
    // the default environment kit. Two different kits cannot share a bank.
    int bank[4]={0,-1,-1,-1},rings=0,reds=0,stars=0;
    for(int y=0;y<EH;y++)for(int x=8;x<c->width-19;x++){
        int id=course_cell(c,x,y);
        if(!valid_part(id))return "Unknown part";
        if(id>=256){
            int k=kit_id(id),b=sheets[k].bank;
            if(bank[b]>=0&&bank[b]!=k)return "Choose one tileset per bank (Main, Extra 1, Extra 2)";
            bank[b]=k;
        }
        rings+=id==24;reds+=id==STAR;stars+=id==23;
    }
    const Theme *preset=themes+c->theme;
    if(bank[1]<0)bank[1]=preset->ground;
    if(bank[2]<0&&preset->extra)bank[2]=preset->extra;
    if(bank[3]<0&&preset->detail)bank[3]=preset->detail;
    if(stars>3)return "Use at most three Star Coins";
    if(rings>16 || reds>128)return "Use at most 16 groups of eight red coins";
    if(rings&&reds!=rings*8)return "Place eight red coins per red ring";
    int redIndex=0,ringIndex=0,starIndex=0;
    // Number event groups in walking order, independently of layer draw order.
    uint8_t events[EH][EW]={{0}};
    int firstRed=c->width;
    for(int x=8;x<c->width-19;x++)for(int y=0;y<EH;y++){
        if(c->tiles[y][x]==STAR){
            if(firstRed>x)firstRed=x;
            events[y][x]=rings?1+redIndex++/8:1;
        }
        if(c->tiles[y][x]==24)events[y][x]=1+ringIndex++;
    }

    uint8_t base[1444];
    FILE *f=fopen(ROOT "NSMB2-EUR.cxi","rb");
    if(!f)return "Cannot open NSMB2-EUR.cxi";
    bool ok=!fseek(f,0x3320d0+0x16d0,SEEK_SET)&&fread(base,sizeof base,1,f)==1;
    fclose(f);
    if(!ok||memcmp(base+136,"J_Kihon",7))return "Unexpected EU course format";
    memset(course_bin,0,sizeof course_bin);
    memset(course_layer,0,sizeof course_layer);
    int w=c->width,goal=w-17,count=1;
    // Block 7 follows the fixed headers. Emit in place to keep the larger
    // actor table off the Switch thread stack.
    uint8_t (*actors)[24]=(uint8_t (*)[24])(course_bin+396);
    put16(actors[0],97);put16(actors[0]+2,goal*16);put16(actors[0]+4,320);
    bool used[326]={[97]=true};
    if(reds&&!rings){
        // Old drafts had red coins but no ring tool. Add the trigger only
        // to the playtest stream, just before the first red coin.
        uint8_t *ring=actors[count++];
        used[205]=true;put16(ring,205);
        put16(ring+2,(firstRed-2)*16);put16(ring+4,28*16);ring[6]=1;
    }
    static const int ids[HOT]={0,0x1000,13,16,30,32,0,0,75,43,0,0,0x101a,0x101c,0x103d};
    // 288 requests the Mega player and mushroom models before the area starts.
    for(int y=0;y<EH&&!used[288];y++)for(int x=8;x<w-19;x++)
        if(c->tiles[y][x]==21){
            used[288]=true;
            put16(actors[count],288);put16(actors[count]+2,128);put16(actors[count++]+4,288);
            break;
        }
    uint8_t heights[EH][EW]={{0}};
    build_towers(c,heights);
    // Keep individual column triggers where possible. If the event budget
    // is exhausted, use the narrowest horizontal groups that fit. Place
    // each controller at the leftmost occupied column of its group.
    uint8_t itemEvent[EW]={0},left[EW];
    int groupWidth=1;
    for(;;groupWidth++){
        memset(left,0,sizeof left);
        int groups=0;
        for(int x=8;x<w-19;x++)for(int y=0;y<EH;y++){
            int t=course_cell(c,x,y);
            if(t>=PARTS||parts[t].actor!=252)continue;
            int group=(x-8)/groupWidth;
            if(!left[group]){left[group]=x;groups++;}
            break;
        }
        if(groups<=44)break;
    }
    int nextItemEvent=20;
    uint8_t *obj=course_layer;
    for(int y=0;y<EH;y++)for(int x=0;x<w;){
        int t=course_cell(c,x,y),id=t<HOT?ids[t]:0,len=1;
        int height=heights[y][x];
        if(height)t=height==1?WALKER:GOOMBA_STACK;
        else if(t==GOOMBA_STACK){x++;continue;}
        if(t==TURF&&course_cell(c,x,y-1)==TURF)id++;
        if(t==TURF||t==COIN||t==BRICK){
            while(x+len<w&&course_cell(c,x+len,y)==t){
                if(t==TURF&&(course_cell(c,x+len,y-1)==TURF)!=(id==0x1001))break;
                len++;
            }
        }
        if(t==TURF&&use_stone_floor(bank[1]))id=ids[STONE];
        if(t<PARTS&&parts[t].actor){
            if(count>=ACTOR_CAP)return "Course actor buffer full";
            uint8_t *actor=actors[count++];
            int type=parts[t].actor,par=parts[t].arg;
            used[type]=true;
            put16(actor,type);put16(actor+2,x*16);put16(actor+4,(16+y)*16);
            switch(type){
            case 139:actor[8]=height;break;
            case 61:case 205:actor[6]=events[y][x];break;
            case 221:case 222:case 223:case 224:case 225:case 226:
                actor[6]=17+(type-221)/2;break;
            case 219:actor[9]=starIndex++<<4;break;
            case 252:
                // One free-standing item. Pipe emission and an empty count
                // leave most pickups waiting for a pipe or event.
                actor[11]=par<<4;
                actor[6]=itemEvent[(x-8)/groupWidth];
                actor[10]=0x10;
                actor[8]=1;
                if(actor[6])break;
                int group=(x-8)/groupWidth;
                if(count>=ACTOR_CAP)return "Course actor buffer full";
                actor[6]=itemEvent[group]=nextItemEvent++;
                memcpy(actors[count],actor,8);
                put16(actors[count]+2,left[group]*16);
                // The top rows can be outside the camera. The on-screen
                // controller must be visible even for a ceiling pickup.
                put16(actors[count]+4,(16+10)*16);
                put16(actors[count++],88);
                used[88]=true;
                break;
            case 56:actor[10]=2;break;
            case 57:actor[6]=18;actor[8]=0x30;actor[9]=0x10;actor[10]=1;break;
            case 58:actor[6]=18;actor[8]=0xf0;actor[10]=1;break;
            case 165:case 280:case 109:actor[8]=par;break;
            case 267:actor[12]=2;break;
            }
        }else if(t){
            bool decor=t==FLOWER||t==BUSH||t==FENCE;
            int width=t==PIPE||decor?2:len,height=t==PIPE?EH-y:decor?2:1;
            if(t>=256){
                int k=kit_id(t);
                id=sheets[k].bank*4096+(t&255);
                ObjectInfo info=objects[k][t&255];
                width=info.w;height=info.h;
                if(x+width>w-19||y+height>EH)return "Move large objects away from the floor or goal";
            }
            if(decor&&bank[1]!=GRASS_KIT&&bank[1]!=themes[1].ground)
                return "Choose matching scenery from Terrain";
            put16(obj,id);put16(obj+2,x);put16(obj+4,16+y-(decor&&y));
            put16(obj+6,width);put16(obj+8,height);
            obj+=16;
        }
        x+=len;
    }
    put16(obj,1);put16(obj+2,goal);put16(obj+4,20);
    put16(obj+6,1);put16(obj+8,10);put16(obj+16,65535);
    layer_size=(int)(obj-course_layer)+18;
    // 17 records of (offset,size). The progress path must end at our flagpole.
    static const int src[]={136,264,288,316,324,352,372,516,1312,1364,0,0,0,0,0,1392,1404};
    static const int size[]={128,24,28,8,28,20,24,0,0,28,0,0,0,0,0,12,40};
    int at=136;
    for(int i=0;i<17;i++){
        uint8_t *p=course_bin+at;
        int n=size[i];
        memcpy(p,base+src[i],n);
        if(i==0){
            memset(p,0,128);
            for(int j=0;j<4;j++)if(bank[j]>=0)strcpy((char*)p+j*32,sheets[bank[j]].name);
        }
        if(i==1)put16(p+10,c->seconds50*50);
        if(i==4&&c->theme){
            memset(p+8,0,20);strcpy((char*)p+8,themes[c->theme].asset);
        }
        if(i==7){
            n=count*24+4;
            if(p!=actors[0])return "Invalid course header";
            memset(p+n-4,255,4);
        }
        if(i==8)for(int j=0;j<326;j++)if(used[j]){put32(p+n,j);n+=4;}
        if(i==9){put16(p+4,(w-1)*16);p[22]=preset->bgm;}
        if(i==16)put16(p+20,(goal+1)*16);
        put32(course_bin+8*i,at);put32(course_bin+8*i+4,n);at+=n;
    }
    return NULL;
}
static bool art;
static void preview_theme(int theme){
    Course room={112,6};
    room.theme=theme;
    for(int y=14;y<EH;y++)for(int x=0;x<room.width;x++)room.tiles[y][x]=TURF;
    notice=compile_course(&room);
    if(notice){mode=EDIT;return;}
    requestedTheme=theme;previewOnly=true;launch=slot+1;
}
static void play_card(void){
    previewOnly=false;requestedTheme=draft.theme;
    if(dirty&&!store_card())return;
    notice=compile_course(&draft);
    if(!notice)launch=slot+1;
}
bool course_prepare(int number,uint8_t *memory){
    if(number<1||number>SLOTS||number!=launch||number!=slot+1)return false;
    snapshot=NULL;
    // Wait for the opening camera zoom before taking the backdrop.
    skyCountdown=(previewOnly||!load_scenery(requestedTheme))?60:0;
    memcpy(memory+COURSE_BIN,course_bin,sizeof course_bin);
    memcpy(memory+COURSE_LAYER,course_layer,layer_size);
    return true;
}
void editor_return(int number){
    // The guest has its own copy. Keep the original cursor, tool and history.
    bool ok=save_scenery();
    if(number==slot+1){
        mode=previewOnly&&ok?PICKER:EDIT;
        notice=previewOnly&&!ok?"Preview unavailable. Use 4x and try again.":NULL;
        previewOnly=false;stroke=false;
    }
    else editor_open();
}
