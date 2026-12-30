// One input register file per worker. Only the last writer to a register matters.
struct VertexFeed {
    Vec4 in[16]{};
    struct Field { AttrSource src; unsigned reg,format; } fields[12];
    unsigned count=0;

    VertexFeed(const VertexLoader &loader,unsigned inputs,uint64_t mapping) {
        unsigned used=0;
        while(inputs) {
            unsigned i=--inputs, reg=(mapping>>(4*i))&15;
            if(used&(1u<<reg)) continue;
            used|=1u<<reg;
            if(i>=12 || i>=loader.attr_count) continue;
            auto &a=loader.attrs[i];
            if((loader.fixed_mask>>i)&1 || !a.data) in[reg]=fixed_attr[i];
            else {
                fields[count++]={a,reg,unsigned(a.type*4+a.count-1)};
                in[reg][3]=1;
            }
        }
    }

    void read(unsigned index) {
        for(unsigned i=0;i<count;i++) {
            auto &a=fields[i].src;
            auto &v=in[fields[i].reg];
            auto p=a.data+size_t(index)*a.stride;
            // Decode common packed model fields with fixed-width loads.
            // A three-component position can end at the buffer boundary.
            switch(fields[i].format) {
            case 2: v={{float(int8_t(p[0])),float(int8_t(p[1])),float(int8_t(p[2])),1}}; continue;
            case 5: v={{float(p[0]),float(p[1]),0,1}}; continue;
            case 6: v={{float(p[0]),float(p[1]),float(p[2]),1}}; continue;
            case 7: v={{float(p[0]),float(p[1]),float(p[2]),float(p[3])}}; continue;
            case 9: v={{float(int16_t(load16(p))),float(int16_t(load16(p+2))),0,1}}; continue;
            case 10: v={{float(int16_t(load16(p))),float(int16_t(load16(p+2))),float(int16_t(load16(p+4))),1}}; continue;
            }
            switch(a.type) {
            case 0:
                for(unsigned c=0;c<a.count;c++) v[c]=float(int8_t(p[c]));
                break;
            case 1:
                for(unsigned c=0;c<a.count;c++) v[c]=float(p[c]);
                break;
            case 2:
                for(unsigned c=0;c<a.count;c++) v[c]=float(int16_t(load16(p+2*c)));
                break;
            default:
                std::memcpy(&v,p,4*a.count);
            }
        }
    }
};
