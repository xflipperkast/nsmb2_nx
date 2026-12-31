// Run in a temporary directory, never in the installation directory.
#include "settings.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
int main(void){
    char path[]="/tmp/nsmb2-settings-XXXXXX";
    assert(mkdtemp(path) && !chdir(path));
    settings_load();
    assert(settings_scale()==4 && option[FPS] && settings_test_save());
    assert(settings_wide()==1);
    settings_peek(true); assert(!settings_wide());
    settings_peek(false); assert(settings_wide()==1);
    settings_change(-1);
    assert(settings_scale()==4 && option[SCALE]==2);
    settings_apply();
    assert(settings_scale()==2);
    for(int l=0;l<5;l++)for(int sw=0;sw<2;sw++)for(int gap=0;gap<5;gap++){
        option[LAYOUT]=l; option[SWAP]=sw; option[GAP]=gap;
        Screen a=screen_bounds(0),b=screen_bounds(1);
        assert(a.w*3==a.h*5 && b.w*3==b.h*4);
        assert((a.w>0)+(b.w>0)==(l<3?2:1));
        assert(a.x+a.w<=1280 && b.x+b.w<=1280 && a.y+a.h<=720 && b.y+b.h<=720);
        assert(a.x+a.w<=b.x || b.x+b.w<=a.x || a.y+a.h<=b.y || b.y+b.h<=a.y);
    }
    settings_peek(true);
    assert(screen_bounds(1).w==320 && screen_bounds(0).w==800);
    settings_peek(false);
    settings_page(-1);
    assert(selection==WORLD_TEST);
    settings_page(-1);
    settings_move(-1);
    assert(selection==KEY_RIGHT);
    settings_move(1);settings_move(1);settings_move(1);
    assert(selection==KEY_A);
    settings_change(1);
    assert(option[KEY_A]==1 && option[KEY_B]==0);
    assert(settings_save());
    option[KEY_A]=0; option[SCALE]=4;
    settings_load();
    assert(option[KEY_A]==1 && option[KEY_B]==0 && settings_scale()==2);
    FILE *f=fopen("NSMB2_NX.ini","w");
    assert(f);
    fputs("resolution=3\nlayout=99\nkey_a=2\n",f);
    fclose(f);
    settings_load();
    assert(option[SCALE]==2 && option[LAYOUT]==4);
    for(int i=KEY_A;i<OPTION_COUNT;i++)assert(option[i]==i-KEY_A);
    f=fopen("normal-save.flag","w");assert(f);fclose(f);
    settings_load();
    assert(!settings_test_save());
    assert(!remove("normal-save.flag") && !remove("NSMB2_NX.ini"));
    assert(!chdir("/") && !rmdir(path));
    puts("Layout, remapping, scale, save override and preference checks passed");
}
