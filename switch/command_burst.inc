// The first word already ran through write(). These are additional
// full-width writes to the same data port, including index wraparound.
static bool write_burst(uint32_t id,const uint32_t *p,unsigned n) {
    auto copy=[&](uint32_t *dst,uint32_t &at,unsigned mask) {
        unsigned offset=at&mask;
        for(unsigned i=0;i<n;) {
            unsigned len=std::min(n-i,mask+1-offset);
            memcpy(dst+offset,p+i,4*len);
            offset=(offset+len)&mask;
            i+=len;
        }
        at=(at&~mask)|offset;
    };
    if(id>=VS_CODE_DATA && id<VS_CODE_DATA+8)
        copy(vs.code,regs[VS_CODE_INDEX],4095);
    else if(id>=VS_SWIZZLE_DATA && id<VS_SWIZZLE_DATA+8)
        copy(vs.swizzle,regs[VS_SWIZZLE_INDEX],127);
    else if(id>=FOG_LUT_DATA && id<FOG_LUT_DATA+8)
        copy(fog_lut,regs[FOG_LUT_INDEX],127);
    else if(id>=LIGHTING_LUT_DATA && id<LIGHTING_LUT_DATA+8) {
        auto &at=regs[LIGHTING_LUT_INDEX];
        unsigned table=(at>>8)&31;
        if(table>=24) return false;
        copy(lighting_lut[table],at,255);
        lighting_lut_version+=n;
    } else if(id>=VS_FLOAT_DATA && id<VS_FLOAT_DATA+8) {
        auto &at=regs[VS_FLOAT_INDEX];
        if(!(at>>31)) return false;
        unsigned i=0;
        while(i<n && float_words) write_float_uniform(p[i++]);
        unsigned offset=at&255;
        for(;i+4<=n;i+=4) {
            if(offset<96) {
                uint32_t reversed[]={p[i+3],p[i+2],p[i+1],p[i]};
                memcpy(&vs.f[offset],reversed,sizeof reversed);
            }
            offset=(offset+1)&255;
        }
        at=(at&~255u)|offset;
        while(i<n) write_float_uniform(p[i++]);
    } else return false;
    regs[id]=p[n-1];
    return true;
}
