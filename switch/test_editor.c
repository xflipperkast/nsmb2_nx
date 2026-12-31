// Run from the project root. All writes are in a fresh temporary directory.
#include <assert.h>
#include <stdlib.h>
#include "settings.c"
static void key(unsigned d){editor_step(d,d,-1,-1,false);}
int main(void){
    char *rom=realpath("extracted/NSMB2-EUR.cxi",NULL);
    char *actors=realpath("build/nx/actors.n2a",NULL);
    char path[]="/tmp/nsmb2-courses-XXXXXX";
    assert(mkdtemp(path)&&!chdir(path));
    assert(rom && actors && !symlink(rom,"NSMB2-EUR.cxi") && !symlink(actors,"actors.n2a"));
    free(rom);free(actors);
    settings_load();
    editor_open();
    key(ED_L);assert(slot==90);
    key(ED_LEFT);assert(slot==89);
    key(ED_R);assert(slot==98);
    key(ED_A);key(ED_A);assert(draft.tiles[12][9]==TURF);
    key(ED_UNDO);assert(!draft.tiles[12][9]);
    key(ED_REDO);assert(draft.tiles[12][9]==TURF);
    key(ED_MINUS);assert(!dirty);
    key(ED_B);key(ED_A);assert(draft.tiles[12][9]==TURF);
    for(int i=0;i<SLOTS;i++){
        draft.tiles[0][9]=i%PARTS;draft.tiles[0][10]=i/PARTS%PARTS;
        draft.tiles[0][11]=i/PARTS/PARTS;
        assert(write_course(i,&draft));
    }
    for(int i=0;i<SLOTS;i++){
        Course c;
        assert(read_course(i,&c)==1);
        assert(c.tiles[0][9]+PARTS*(c.tiles[0][10]+PARTS*c.tiles[0][11])==i);
    }
    static uint32_t panel[720*1280];
    menu=true;
    uint8_t legacy[EW*EH+3]={112,6};
    legacy[11]=POWER;legacy[sizeof legacy-1]=2;
    for(int v=1;v<=2;v++){
        int len=sizeof legacy-2+v;
        uint32_t header[]={v==1?0x3143324e:0x3243324e,checksum(legacy,len)};
        FILE *old=fopen("courses/01.lvl","wb");
        assert(old&&fwrite(header,sizeof header,1,old)&&fwrite(legacy,len,1,old)&&!fclose(old));
        Course c;assert(read_course(0,&c)==1&&c.tiles[0][9]==POWER&&c.theme==(v==2?2:0));
    }
    surface=panel;
    for(int i=3;i<=6;i++){
        assert(load_sky(i));
        box(0,0,1280,720,0,0xff00ffff);
        outdoors(i,0,80,1280,640);
        uint32_t first=checksum(panel+80*1280,640*1280*4);
        box(0,0,1280,720,0,0x000000ff);
        outdoors(i,0,80,1280,640);
        assert(first==checksum(panel+80*1280,640*1280*4));
    }
    for(int i=0;i<THEMES;i++){
        draft.theme=i;assert(load_sky(i)&&!compile_course(&draft));
        assert(!strcmp((char*)course_bin+324+8,themes[i].asset));
        int zone=course_bin[72]+256*course_bin[73];
        assert(themes[i].bgm>0&&course_bin[zone+22]==themes[i].bgm);
    }
    for(int i=0;i<THEMES;i++){
        draft.theme=i;open_parts(KIT_TAB);
        assert(sheet==AUTO_TERRAIN&&terrain[0]==TURF);
        for(int j=0;j<terrainCount;j++)assert(valid_part(terrain[j])&&fits_theme(terrain[j],i));
        assert(!compile_course(&draft));
        assert(!strcmp((char*)course_bin+168,sheets[themes[i].ground].name));
        if(themes[i].extra)assert(!strcmp((char*)course_bin+200,sheets[themes[i].extra].name));
        if(themes[i].detail)assert(!strcmp((char*)course_bin+232,sheets[themes[i].detail].name));
    }
    draft.theme=0;
    for(int i=0;i<CATEGORY_COUNT;i++){
        open_parts(i);
        for(pick=0;pick<pick_count();pick+=PAGE_SIZE)settings_draw(panel);
    }
    key(ED_Y);assert(sheet==ALL_SETS);key(ED_B);assert(sheet==AUTO_TERRAIN);
    key(ED_B);assert(mode==EDIT);
    draft.tiles[8][23]=object_id(16,10);commit_edit();
    choose_theme(3);
    assert(draft.theme==3&&course_cell(&draft,23,8)==STONE&&draft.tiles[8][23]==object_id(16,10)&&tool==TURF);
    key(ED_PICK);assert(tab==KIT_TAB&&sheet==AUTO_TERRAIN);
    key(ED_RIGHT);key(ED_A);assert(kit_id(tool)==themes[3].ground);
    key(ED_UNDO);assert(draft.theme==0&&draft.tiles[8][23]==object_id(16,10));
    key(ED_REDO);assert(draft.theme==3&&course_cell(&draft,23,8)==STONE&&draft.tiles[8][23]==object_id(16,10));
    choose_theme(14);assert(course_cell(&draft,23,8)==object_id(16,10));
    starter(&draft);open_parts(KIT_TAB);key(ED_Y);
    int total=0;
    for(sheet=0;sheet<SHEETS;sheet++){
        for(pick=0;pick<pick_count();pick++){
            if(pick%PAGE_SIZE==0)settings_draw(panel);
            int id=object_id(sheet,pick);
            assert(valid_part(id));
            draft.manual=fits_theme(id,0)?0:1<<sheets[sheet].bank;
            draft.tiles[0][8]=id;
            assert(!compile_course(&draft));
            assert(course_layer[0]==pick&&course_layer[1]==sheets[sheet].bank*16);
            total++;
        }
    }
    assert(total==2188);
    mode=EDIT;
    for(int k=0;k<SHEETS;k++){
        choose_tool(object_id(k,0));
        settings_draw(panel);
    }
    choose_tool(TURF);
    mode=EDIT;sheet=-1;starter(&draft);
    for(int i=1;i<PARTS;i++){
        draft.tiles[0][8]=i;
        if(i!=24)assert(!compile_course(&draft));
        tool=i;settings_draw(panel);
    }
    starter(&draft);
    // A drag through ten rows paints eleven visible Goombas. The engine
    // should get two non-overlapping towers, not ten three-high actors.
    Course towers={64,6};
    for(int y=4;y<=13;y++)towers.tiles[y][24]=GOOMBA_STACK;
    assert(!compile_course(&towers));
    assert(course_bin[420]==139&&course_bin[424]==(16+5)*16%256&&course_bin[428]==3);
    assert(course_bin[444]==139&&course_bin[448]==(16+13)*16%256&&course_bin[452]==8);
    assert(course_bin[468]==255);
    towers=(Course){64,6};
    towers.tiles[13][12]=GOOMBA_STACK;
    assert(!compile_course(&towers)&&course_bin[428]==2&&course_bin[444]==255);
    towers.tiles[12][12]=BRICK;
    assert(!compile_course(&towers)&&course_bin[420]==135&&course_bin[444]==255);
    towers.tiles[0][8]=GOOMBA_STACK;
    assert(!compile_course(&towers)&&course_bin[420]==135&&!tower_cell(&towers,8,-1));
    draft.tiles[0][8]=STAR;
    assert(!compile_course(&draft)&&course_bin[420]==205&&course_bin[426]==1&&course_bin[450]==1);
    draft.tiles[0][9]=24;
    assert(compile_course(&draft));
    for(int i=10;i<17;i++)draft.tiles[0][i]=STAR;
    assert(!compile_course(&draft));
    draft.manual=2;draft.tiles[0][8]=object_id(1,0);draft.tiles[0][9]=object_id(2,0);
    assert(compile_course(&draft));
    starter(&draft);
    printf("%d themes, %d tools, %d sheets, %d objects checked\n",THEMES,PARTS,SHEETS,total);
    for(int i=0;i<3;i++){
        draft.theme=i;
        for(int x=8;x<draft.width-19;x++){
            cx=x;cy=x%16;tool=x%PARTS;clamp_cursor();settings_draw(panel);
        }
    }
    starter(&draft);
    for(int i=15;i<=22;i++){
        draft.tiles[9][9]=i;
        assert(!compile_course(&draft));
        int a=396+24+(i==21?24:0);
        if(i==21)assert(course_bin[420]==32&&course_bin[421]==1);
        assert(course_bin[a]==252&&course_bin[a+6]==20&&course_bin[a+11]==parts[i].arg*16);
        assert(course_bin[a+24]==88&&course_bin[a+30]==20);
    }
    starter(&draft);
    Course crowded={112,6};
    for(int y=2;y<13;y++)for(int x=9;x<24;x++)crowded.tiles[y][x]=15;
    assert(!compile_course(&crowded));
    int pickups=0,triggers=0;
    for(int a=420;course_bin[a]!=255;a+=24){
        int x=course_bin[a+2]/16+16*course_bin[a+3];
        assert(course_bin[a+6]==20+x-9);
        if(course_bin[a]==88)triggers++;
        else {assert(course_bin[a]==252);pickups++;}
    }
    assert(pickups==165&&triggers==15);
    for(int x=24;x<54;x++)crowded.tiles[2][x]=18;
    assert(!compile_course(&crowded));
    crowded.width=160;
    for(int y=0;y<16;y++)for(int x=8;x<141;x++)crowded.tiles[y][x]=15;
    assert(!compile_course(&crowded));
    pickups=triggers=0;
    for(int a=420;course_bin[a]!=255;a+=24){
        int x=course_bin[a+2]/16+16*course_bin[a+3];
        assert(course_bin[a+6]==20+(x-8)/4 && course_bin[a+6]<=63);
        if(course_bin[a]==88){
            assert((x-8)%4==0);
            assert(course_bin[a+4]+256*course_bin[a+5]==26*16);
            triggers++;
        }
        else {assert(course_bin[a]==252);pickups++;}
    }
    assert(pickups==2128 && triggers==34);
    Course before=draft;
    open_parts(THEME_TAB);pick=13;key(ED_Y);
    assert(previewOnly&&course_request()==99&&!memcmp(&before,&draft,sizeof draft));
    static uint16_t render[1664*1024];
    for(int i=0;i<1664*1024;i++)render[i]=0xf800;
    render[1599*1024+959]=0x001f;
    course_capture_ready(render);assert(course_preview_done());
    editor_launched();editor_return(99);
    assert(mode==PICKER&&load_scenery(13)&&scenery[0][0]==31&&scenery[479][799]==0xf800);
    assert(!memcmp(&before,&draft,sizeof draft));
    key(ED_B);
    dirty=true;
    key(ED_PLUS);assert(course_request()==99&&!dirty);
    uint8_t *memory=calloc(1,COURSE_LAYER+sizeof course_layer);
    assert(memory && course_prepare(99,memory));
    uint8_t *bin=memory+COURSE_BIN,*layer=memory+COURSE_LAYER;
    assert(bin[0]==136 && bin[4]==128 && bin[274]==44 && bin[275]==1);
    assert(layer[layer_size-2]==255 && layer[layer_size-1]==255);
    assert(layer[layer_size-18]==1 && layer[layer_size-16]==95);
    assert(!course_prepare(0,memory)&&!course_prepare(100,memory));
    free(memory);
    int column=cx;
    editor_launched();assert(!editor_active()&&!course_request());
    editor_return(99);assert(mode==EDIT && cx==column);
    key(ED_PLUS);assert(course_request()==99);
    editor_launch_failed();assert(!course_request());
    for(int x=8;x<90;x++)for(int y=0;y<5;y++)draft.tiles[y][x]=WALKER;
    assert(!compile_course(&draft));
    FILE *bad=fopen("courses/01.lvl","wb");assert(bad);fclose(bad);
    assert(read_course(0,&draft)==-1);
    puts("99 slots, editor history, art, course streams and launch checks passed");
}
