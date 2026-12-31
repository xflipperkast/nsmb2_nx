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
    for(int i=0;i<3;i++){
        draft.theme=i;
        for(int x=8;x<draft.width-19;x++){
            cx=x;cy=x%16;tool=x%PARTS;clamp_cursor();settings_draw(panel);
        }
    }
    starter(&draft);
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
    memset(draft.tiles,WALKER,sizeof draft.tiles);
    assert(compile_course(&draft));
    FILE *bad=fopen("courses/01.lvl","wb");assert(bad);fclose(bad);
    assert(read_course(0,&draft)==-1);
    puts("99 slots, editor history, art, course streams and launch checks passed");
}
