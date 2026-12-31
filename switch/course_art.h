#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdbool.h>
// Read ETC1A4 in the same 8x8 tile order as raster.comp. The editor uses
// the upper-left origin of the texture sheet rather than PICA sampler UVs.
static bool unpack_sheet(FILE *f,long offset,uint32_t *dst,int w,int h){
    static uint32_t data[512*512/4];
    if(fseek(f,offset,SEEK_SET)||fread(data,1,w*h,f)!=(size_t)(w*h))return false;
    static const int mag[8][2]={{2,8},{5,17},{9,29},{13,42},{18,60},{24,80},{33,106},{47,183}};
    for(int y=0;y<h;y++)for(int x=0;x<w;x++){
        const uint32_t *p=data+((y/8)*(w/8)+x/8)*16+(y&4)*2+(x&4);
        unsigned bit=(x&3)*4+(y&3),lo=p[2],hi=p[3];
        int b=((hi&1)?y:x)&2;
        int d=mag[(hi>>(b?2:5))&7][(lo>>bit)&1];
        if((lo>>(16+bit))&1)d=-d;
        uint32_t rgba=((p[bit/8]>>(bit%8*4))&15)*17u<<24;
        for(int k=0;k<3;k++){
            int v=(hi>>(24-8*k))&255;
            if(hi&2){
                int delta=((v&7)^4)-4;
                v=((v>>3)+(b?delta:0))&31;v=(v<<3)|(v>>2);
            }else v=((v>>(b?0:4))&15)*17;
            v+=d;rgba|=(uint32_t)(v<0?0:v>255?255:v)<<(8*k);
        }
        dst[y*w+x]=rgba;
    }
    return true;
}
