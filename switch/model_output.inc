// Common model output layout, validated once per draw. PICA can omit
// individual components, so only use full vector copies for exact matches.
struct ModelOutput {
    bool direct=false,viewW=false,texW=false,second=false;
    void prepare(const uint8_t *src,const uint8_t *dst,unsigned count) {
        constexpr int expected[]={0,1,2,3,4,5,6,7,18,19,20,21,8,9,10,11,12,13,16,-1,14,15};
        unsigned mask=0;
        for(unsigned i=0;i<count;++i) {
            unsigned k=src[i];
            if(k>=22 || expected[k]!=dst[i]) return;
            mask|=1u<<k;
        }
        constexpr unsigned required=0x3ffffu ^ (1u<<11);
        if((mask&required)!=required || ((mask>>20)==1 || (mask>>20)==2)) return;
        viewW=mask&(1u<<11);
        texW=mask&(1u<<18);
        second=mask>>20;
        direct=true;
    }
    void write(Vertex &v,const Vec4 *out) const {
        memcpy(v.a+POS,out,2*sizeof(Vec4));
        for(unsigned i=0;i<4;i++)
            v.a[COLOR+i]=std::fmin(std::fabs(out[3][i]),1.f);
        memcpy(v.a+TEX0,out+4,8);
        if(second) memcpy(v.a+TEX1,out+5,8);
        else v.a[TEX1]=v.a[TEX1+1]=0;
        v.a[TEX0_W]=texW ? out[4][2] : 0;
        v.a[17]=0;
        memcpy(v.a+VIEW,out+2,12);
        v.a[21]=viewW ? out[2][3] : 0;
        v.a[TEX2]=v.a[TEX2+1]=0;
    }
};
