// EU sprite IDs cross-checked against the NSMB2 Sprite Database and
// records from the local game. Index 0..14 is the original toolbar ABI.
typedef struct {const char *name;unsigned short actor;unsigned char arg;} Part;
static const Part parts[]={
    {"Eraser",0},{"Ground",0},{"Coin",0},{"Brick",0},{"? block",0},{"Power-up",0},
    {"Goomba",135},{"Stack",139},{"Pipe",0},{"Stone",0},{"Note",21},{"Red coin",61},
    {"Flower",0},{"Bloom",0},{"Rail",0},
    {"Mushroom",252,0},
    {"Fire flower",252,2},
    {"Super leaf",252,4},
    {"Gold flower",252,5},
    {"Mini shroom",252,6},
    {"Super star",252,7},
    {"Mega shroom",252,9},
    {"1-Up",252,11},
    {"Star coin",219,0},
    {"Red ring",205,0},
    {"Gold ring",206,0},
    {"Clock +50",280,0},
    {"Clock +10",280,1},
    {"Bubble coin",56,0},
    {"Coin burst",57,0},
    {"Fountain",58,0},
    {"Gold block",20,0},
    {"Flying ?",24,0},
    {"Winged 1-Up",25,0},
    {"Roulette",26,0},
    {"POW",27,0},
    {"Coin roulette",273,0},
    {"Long ?",267,0},
    {"Spring",106,0},
    {"Green Koopa",165,0},
    {"Red Koopa",165,1},
    {"Shell",165,16},
    {"Paratroopa",185,0},
    {"Bone Goomba",136,0},
    {"Mini Goomba",137,0},
    {"Paragoomba",138,0},
    {"Bob-omb",29,0},
    {"Parabomb",184,0},
    {"Buzzy Beetle",158,0},
    {"Spiny",232,0},
    {"Spike Top",159,0},
    {"Boomerang",31,0},
    {"Fire Bro",32,0},
    {"Hammer Bro",33,0},
    {"Sledge Bro",34,0},
    {"Dry Bones",110,0},
    {"Giant Bones",111,0},
    {"Swooper",8,0},
    {"Crowber",140,0},
    {"Boo",228,0},
    {"Big Boo",229,0},
    {"Wiggler",99,0},
    {"Pokey",213,0},
    {"Piranha",175,0},
    {"Big plant",176,0},
    {"Fire plant",177,0},
    {"Giant fire",178,0},
    {"Bone plant",179,0},
    {"Giant bone",180,0},
    {"Pipe plant",183,0},
    {"Pipe fire",171,0},
    {"Coin Coffer",91,0},
    {"Scuttlebug",93,0},
    {"Lakitu",104,0},
    {"Chomp",244,0},
    {"Cheep Cheep",194,0},
    {"Big fish",195,0},
    {"Coin fish",196,0},
    {"Jumping fish",197,0},
    {"Spiny fish",200,0},
    {"Fish Bone",83,0},
    {"Blooper",95,0},
    {"Nanny",96,0},
    {"Porcupuffer",89,0},
    {"Cheep Chomp",3,0},
    {"Urchin",240,0},
    {"Thwomp",77,0},
    {"Big Thwomp",76,0},
    {"Whomp",9,0},
    {"Amp",16,0},
    {"Lava bubble",35,0},
    {"Lava arc",36,0},
    {"Fuzzy",51,0},
    {"Fire bar",78,0},
    {"Fire Snake",82,0},
    {"Grinder",92,0},
    {"Big grinder",322,0},
    {"Flame Chomp",113,0},
    {"Bill blaster",115,0},
    {"Turret",116,0},
    {"Banzai gun",117,0},
    {"Bullet Bill",118,0},
    {"Banzai Bill",119,0},
    {"Spike ball",234,0},
    {"Big spikes",236,0},
    {"Ice ball",270,0},
    {"Big ice ball",271,0},
    {"Bouncy ball",279,0},
    {"Skewer left",63,0},
    {"Skewer right",64,0},
    {"Crate",114,0},
    {"Trampoline",123,0},
    {"Mushroom",124,0},
    {"Snow cap",321,0},
    {"Horizontal",144,0},
    {"Vertical",145,0},
    {"Seesaw",150,0},
    {"Scale lift",151,0},
    {"Wheel",154,0},
    {"Tower ledge",189,0},
    {"Checkers",190,0},
    {"Sand ledge",191,0},
    {"Castle ledge",192,0},
    {"Sea ledge",193,0},
    {"Rock",207,0},
    {"Big rock",208,0},
    {"Swing rope",209,0},
    {"Tightrope",210,0},
    {"Barrel",227,0},
    {"Vine",239,0},
    {"Ruins floor",307,0},
    {"Sand floor",308,0},
    {"Sea floor",313,0},
    {"Tower floor",318,0},
    {"P switch",225,0},
    {"? switch",223,0},
    {"! switch",221,0},
    {"! brick",222,0},
    {"? brick",224,0},
    {"P brick",226,0},
    {"Sign right",109,0},
    {"Sign up",109,2},
    {"Sign left",109,1},
    {"Flipper",94,0},
    {"Hidden jump",247,0},
    {"Spider web",108,0},
    {"Water",15,0},
    {"Lava",12,0},
    {"Poison",13,0},
    {"Clouds",14,0},
    {"Spores",317,0},
    {"Birds",323,0},
    {"Bubbles",1,0},
    {"Down current",2,0},
    {"Current",11,0},
    {"Whirlpool",242,0},
    {"Crater",19,0},
    {"Flame right",4,0},
    {"Flame down",5,0},
    {"Flame left",6,0},
    {"Flame up",7,0},
};
enum {PARTS=sizeof parts/sizeof parts[0], HOT=15, PAGE_SIZE=24};
typedef struct {const char *name;int bank,tex,hd,count,data,bytes;} Sheet;
typedef struct {const char *asset,*name;int ground,extra,detail,bgm,tex,w,h,format;} Theme;
#include "course_index.h"
static const struct {const char *name;int first;} categories[]={
    {"Tools",0},{"Items",15},{"Enemies",39},{"Hazards",86},{"Platforms",110},{"Switches",134},{"Themes",PARTS},{"Terrain",PARTS}
};
enum {CATEGORY_COUNT=sizeof categories/sizeof categories[0], THEME_TAB=CATEGORY_COUNT-2, KIT_TAB=CATEGORY_COUNT-1};
// These sheets contain wall or platform graphics in the usual floor slots.
static bool use_stone_floor(int k){
    return k==8||k==9||k==16||k==24||(k>=26&&k<=28);
}
static int kit_id(int id){return (id>>8)-1;}
static int object_id(int k,int i){return (k+1)*256+i;}
static bool valid_part(int t){
    if(t<PARTS)return t>=0;
    int k=kit_id(t);
    return (unsigned)k<SHEETS&&(t&255)<sheets[k].count;
}
static const char *part_name(int id){
    if(id<PARTS)return parts[id].name;
    static char buf[32];
    snprintf(buf,sizeof buf,"Tile %03d",id&255);
    return buf;
}
static const char *kit_name(int k){
    const char *s=sheets[k].name;
    return k?strchr(s,'_')+1:"Blocks & pipes";
}
typedef struct {uint8_t w,h;uint16_t start;} ObjectInfo;
static uint16_t cells[10000];
static ObjectInfo objects[SHEETS][174];
static bool index_objects(FILE *f){
    uint8_t hd[174*6],data[8192];
    int next=0;
    for(int k=0;k<SHEETS;k++){
        const Sheet *kit=sheets+k;
        if(kit->count>174||kit->bytes>sizeof data||fseek(f,kit->hd,SEEK_SET)||
           fread(hd,6,kit->count,f)!=kit->count||fseek(f,kit->data,SEEK_SET)||
           fread(data,1,kit->bytes,f)!=kit->bytes)return false;
        for(int i=0;i<kit->count;i++){
            const uint8_t *o=hd+6*i;
            int at=o[0]+256*o[1];
            if(at>=kit->bytes)return false;
            int w=o[2],h=o[3];
            if(!w||!h||next+w*h>sizeof cells/sizeof cells[0])return false;
            objects[k][i]=(ObjectInfo){w,h,next};
            // Layout commands use a single byte for slope controls and row ends.
            int x=0,y=0;
            while(at<kit->bytes&&y<h){
                int op=data[at++];
                if(op==255)break;
                if(op==254){x=0;y++;continue;}
                if(op>=128)continue;
                if(at+2>kit->bytes)return false;
                int tile=data[at]+((data[at+1]&1)<<8);
                if(x<w&&tile<441)cells[next+y*w+x]=tile;
                x++;at+=2;
            }
            next+=w*h;
        }
    }
    return true;
}
static bool grass_decor(int t){return t==FLOWER||t==BUSH||t==FENCE;}
static bool grass_kit(int k){return k==GRASS_KIT||k==themes[1].ground;}
static bool fits_theme(int id,int t){
    const Theme *preset=themes+t;
    if(grass_decor(id))return grass_kit(preset->ground);
    if(id<256)return true;
    int k=kit_id(id);
    return !k||k==preset->ground||k==preset->extra||k==preset->detail;
}
