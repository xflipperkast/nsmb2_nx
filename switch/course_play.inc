// The playtest process owns two independent course streams. No standard
// level filename or RomFS offset is substituted. EU course data is little endian.
static int course_cell(const Course *c,int x,int y){
    if(y<0||y>=EH||x<0||x>=c->width)return AIR;
    if(x<8||x>=c->width-19)return y>=14?TURF:AIR;
    return c->tiles[y][x];
}
static void put16(uint8_t *p,unsigned n){p[0]=n;p[1]=n>>8;}
static void put32(uint8_t *p,unsigned n){put16(p,n);put16(p+2,n>>16);}
static uint8_t course_bin[4096],course_layer[16*(EW*EH+1)+2];
static int layer_size;
static const char *compile_course(const Course *c){
    // Use the EU grassland's tileset list, camera and environment defaults.
    uint8_t base[1444];
    FILE *f=fopen(ROOT "NSMB2-EUR.cxi","rb");
    if(!f)return "Cannot open NSMB2-EUR.cxi";
    bool ok=!fseek(f,0x3320d0+0x16d0,SEEK_SET)&&fread(base,sizeof base,1,f)==1;
    fclose(f);
    if(!ok||memcmp(base+136,"J_Kihon",7))return "Unexpected EU course format";
    memset(course_bin,0,sizeof course_bin);
    memset(course_layer,0,sizeof course_layer);
    int w=c->width,goal=w-17,count=1;
    uint8_t actors[96][24]={{0}};
    put16(actors[0],97);put16(actors[0]+2,goal*16);put16(actors[0]+4,320);
    bool used[256]={[97]=true};
    static const int ids[PARTS]={0,0x1000,13,16,30,32,0,0,75,41,0x1035,14,0x101a,0x101c,0x103d};
    uint8_t *obj=course_layer;
    for(int y=0;y<EH;y++)for(int x=0;x<w;){
        int t=course_cell(c,x,y),id=ids[t],len=1;
        if(t==TURF&&course_cell(c,x,y-1)==TURF)id++;
        if(t==TURF||t==COIN||t==BRICK){
            while(x+len<w&&course_cell(c,x+len,y)==t){
                if(t==TURF&&(course_cell(c,x+len,y-1)==TURF)!=(id==0x1001))break;
                len++;
            }
        }
        if(t==WALKER||t==TURTLE){
            if(count>=96)return "Limit of 95 enemies per course";
            uint8_t *actor=actors[count++];
            int type=t==WALKER?135:139;
            used[type]=true;
            put16(actor,type);put16(actor+2,x*16);put16(actor+4,(16+y)*16);
            if(type==139)actor[9]=0x13;
        }else if(t){
            bool decor=t==FLOWER||t==BUSH||t==FENCE;
            put16(obj,id);put16(obj+2,x);put16(obj+4,16+y-(decor&&y));
            put16(obj+6,t==PIPE||decor?2:len);put16(obj+8,t==PIPE?EH-y:decor?2:1);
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
        if(i==1)put16(p+10,c->seconds50*50);
        if(i==4&&c->theme){
            memset(p+8,0,20);strcpy((char*)p+8,c->theme==1?"Nohara":"Nohara_Night");
        }
        if(i==7){
            n=count*24+4;
            memcpy(p,actors,n-4);memset(p+n-4,255,4);
        }
        if(i==8)for(int j=0;j<256;j++)if(used[j]){put32(p+n,j);n+=4;}
        if(i==9)put16(p+4,(w-1)*16);
        if(i==16)put16(p+20,(goal+1)*16);
        put32(course_bin+8*i,at);put32(course_bin+8*i+4,n);at+=n;
    }
    return NULL;
}
static bool art;
static void play_card(void){
    if(dirty&&!store_card())return;
    notice=compile_course(&draft);
    if(!notice)launch=slot+1;
}
bool course_prepare(int number,uint8_t *memory){
    if(number<1||number>SLOTS||number!=launch||number!=slot+1)return false;
    memcpy(memory+COURSE_BIN,course_bin,sizeof course_bin);
    memcpy(memory+COURSE_LAYER,course_layer,layer_size);
    return true;
}
void editor_return(int number){
    // The guest has its own copy. Keep the original cursor, tool and history.
    if(number==slot+1){mode=EDIT;notice=NULL;stroke=false;}
    else editor_open();
}
