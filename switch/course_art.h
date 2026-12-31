#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdbool.h>
// Read ETC1A4 in the same 8x8 tile order as raster.comp. The editor uses
// the upper-left origin of the texture sheet rather than PICA sampler UVs.
static bool unpack_texture(FILE *f,long offset,uint32_t *dst,int w,int h,bool alpha){
    static uint32_t data[512*512/4];
    if(w>512||h>512||w<=0||h<=0||w%8||h%8)return false;
    size_t bytes=w*h/(alpha?1:2);
    if(fseek(f,offset,SEEK_SET)||fread(data,1,bytes,f)!=bytes)return false;
    static const int mag[8][2]={{2,8},{5,17},{9,29},{13,42},{18,60},{24,80},{33,106},{47,183}};
    for(int y=0;y<h;y++)for(int x=0;x<w;x++){
        int sub=((y/8)*(w/8)+x/8)*16+(y&4)*2+(x&4);
        const uint32_t *p=data+(alpha?sub:sub/2);
        unsigned bit=(x&3)*4+(y&3),lo=p[alpha?2:0],hi=p[alpha?3:1];
        int b=((hi&1)?y:x)&2;
        int d=mag[(hi>>(b?2:5))&7][(lo>>bit)&1];
        if((lo>>(16+bit))&1)d=-d;
        uint32_t rgba=alpha?((p[bit/8]>>(bit%8*4))&15)*17u<<24:0xff000000u;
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
static bool unpack_sheet(FILE *f,long offset,uint32_t *dst,int w,int h){
    return unpack_texture(f,offset,dst,w,h,true);
}
static bool stock_icon(FILE *f,long offset,uint32_t *dst){
    uint16_t pixels[4096];
    if(fseek(f,offset,SEEK_SET)||fread(pixels,sizeof pixels,1,f)!=1)return false;
    for(int y=0;y<64;y++)for(int x=0;x<64;x++){
        int m=(x&1)|((y&1)<<1)|((x&2)<<1)|((y&2)<<2)|((x&4)<<2)|((y&4)<<3);
        unsigned p=pixels[((y/8)*8+x/8)*64+m];
        dst[y*64+x]=((p>>12)|((p&0xf00)>>0)|((p&0xf0)<<12)|((p&15)<<24))*17u;
    }
    return true;
}
