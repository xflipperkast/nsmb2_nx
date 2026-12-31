// The first fifteen saved IDs never change. Recently chosen parts occupy
// toolbar positions independently from the IDs stored on the canvas.
static int hot[HOT]={0,1,2,3,4,5,6,7,8,9,10,11,12,13,14};
static int tab,pick,sheet=-1,previousPick,hotIndex=1;
static bool suppressTouch;
enum { AUTO_TERRAIN=-2, ALL_SETS=-1 };

static int terrain[174*4],terrainCount;
static void reset_terrain_tools(void){
    // Leave common items and enemies in the recent bar.
    for(int i=2;i<HOT;i++)if(!fits_theme(hot[i],draft.theme))hot[i]=-1;
    for(int i=2;i<HOT;i++)if(hot[i]<0){
        for(int id=COIN;id<PARTS;id++){
            if(!fits_theme(id,draft.theme))continue;
            int j=0;while(j<HOT&&hot[j]!=id)j++;
            if(j==HOT){hot[i]=id;break;}
        }
    }
    tool=hot[hotIndex];
}
static void theme_terrain(void){
    const Theme *t=themes+draft.theme;
    int kits[]={t->ground,t->extra,t->detail};
    terrainCount=0;
    terrain[terrainCount++]=TURF;
    for(int b=0;b<3;b++)if(kits[b]){
        int k=kits[b];
        for(int i=0;i<sheets[k].count;i++){
            if(!b&&!use_stone_floor(k)&&!i)continue;
            terrain[terrainCount++]=object_id(k,i);
        }
    }
    // Shared blocks and pipes come last. Markers stay in advanced mode.
    for(int i=13;i<sheets[0].count;i++)terrain[terrainCount++]=object_id(0,i);
}
static int pick_count(void){
    if(tab==THEME_TAB)return THEMES;
    if(tab==0&&!grass_kit(themes[draft.theme].ground))return FLOWER;
    if(tab==KIT_TAB&&sheet==AUTO_TERRAIN)return terrainCount;
    if(tab==KIT_TAB)return sheet<0?SHEETS:sheets[sheet].count;
    return categories[tab+1].first-categories[tab].first;
}
static void open_parts(int category){
    tab=category;sheet=-1;pick=tab==THEME_TAB?draft.theme:0;
    if(tab==KIT_TAB){sheet=AUTO_TERRAIN;theme_terrain();}
    mode=PICKER;suppressTouch=true;stroke=false;notice=NULL;
}
static void choose_tool(int t){
    tool=t;
    for(int i=0;i<HOT;i++)if(hot[i]==t){hotIndex=i;return;}
    memmove(hot+3,hot+2,(HOT-3)*sizeof hot[0]);
    hotIndex=2;hot[2]=t;
}
static void choose_theme(int t){
    mode=EDIT;
    if(t!=draft.theme||draft.manual){
        draft.theme=t;draft.manual=0;commit_edit();
    }
    reset_terrain_tools();choose_tool(TURF);tab=KIT_TAB;
    notice=theme_notice(&draft);
    if(!notice)notice="Theme applied     X  Matching terrain     ZL  Undo";
}
static void pick_step(unsigned down,int dx,int dy,int shoulder,bool tap,int x,int y){
    if(tab==THEME_TAB&&((down&ED_Y)||(tap&&y>=642&&x>=360&&x<730))){
        preview_theme(pick);return;
    }
    if(tab==KIT_TAB&&((down&ED_Y)||(tap&&y>=642&&x>=360&&x<730))){
        if(sheet==AUTO_TERRAIN){sheet=ALL_SETS;pick=0;}
        else open_parts(KIT_TAB);
        return;
    }
    if((down&(ED_B|ED_PICK))||(tap&&y>=642)){
        if(tab==KIT_TAB&&sheet>=0){sheet=-1;pick=previousPick;}
        else if(tab==KIT_TAB&&sheet==ALL_SETS)open_parts(KIT_TAB);
        else{mode=EDIT;suppressTouch=true;}
        return;
    }
    int next=tab;
    if(tap&&y>=74&&y<134&&x>=32&&x<1248)next=(x-32)/152;
    if(shoulder)next=(tab+CATEGORY_COUNT+shoulder)%CATEGORY_COUNT;
    if(next!=tab){open_parts(next);return;}
    int n=pick_count(),start=pick/PAGE_SIZE*PAGE_SIZE;
    int page=(down&ED_REDO?1:0)-(down&ED_UNDO?1:0);
    if(tap&&y<72&&x>=938)page=x<1100?-1:1;
    if(page){
        int pages=(n+PAGE_SIZE-1)/PAGE_SIZE;
        pick=((pick/PAGE_SIZE+pages+page)%pages)*PAGE_SIZE;
        return;
    }
    if(dx||dy)pick=(pick+n+dx+6*dy)%n;
    if(tap&&x>=34&&x<1246&&y>=145&&y<637){
        int i=start+(y-145)/123*6+(x-34)/202;
        if(i>=n)return;
        pick=i;down|=ED_A;
    }
    if(!(down&ED_A))return;
    if(tab==THEME_TAB){choose_theme(pick);suppressTouch=true;return;}
    else if(tab==KIT_TAB&&sheet==AUTO_TERRAIN)choose_tool(terrain[pick]);
    else if(tab==KIT_TAB&&sheet<0){sheet=previousPick=pick;pick=0;return;}
    else choose_tool(tab==KIT_TAB?object_id(sheet,pick):categories[tab].first+pick);
    mode=EDIT;suppressTouch=true;
    if(tool==29||tool==30)notice="Place a ? switch to trigger the coins";
}
