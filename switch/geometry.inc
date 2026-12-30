// A native function fixes the program and swizzles. Compare all remaining
// shader inputs byte for byte, in the order of the unique vertex list.
// Index topology, clipping, lighting and textures are applied after reuse.
struct MeshEntry {
    std::vector<uint8_t> key;
    // A draw keeps the output alive through packet assembly, even on
    // wraparound of the existing mesh slots.
    std::shared_ptr<std::vector<Vertex>> vertices;
    std::vector<uint8_t> clip;
    uint32_t hash=0;
    Vec4 values[96];
    uint8_t regs_read[96];
    unsigned used=0;

    void record(const uint8_t (&reads)[3][128]) {
        used=0;
        for(unsigned i=0;i<96;i++) if(reads[0][i]|reads[1][i]|reads[2][i]) {
            regs_read[used]=i;
            memcpy(values+used,vs.f+i,sizeof(Vec4));
            ++used;
        }
    }

    bool unchanged() const {
        for(unsigned j=0;j<used;j++)
            if(memcmp(values+j,vs.f+regs_read[j],sizeof(Vec4))) return false;
        return true;
    }
};

static MeshEntry *match_mesh(const VertexLoader &loader,const OutputMap &map,
                             const std::vector<uint32_t> &indices) {
    unsigned count=(regs[VS_INPUT_CONFIG]&15)+1;
    if(count>12 || count>loader.attr_count || indices.size()>16384 || indices.size()<32) return nullptr;
    // Round-robin retention lets several poses of one model coexist.
    // Cap live vertex storage as well as entry count for large models.
    static MeshEntry slots[256];
    static unsigned head=0,live=0,total=0;
    static std::vector<uint8_t> key;
    key.clear();
    auto append=[](const void *src,size_t bytes) {
        size_t off=key.size();
        key.resize(off+bytes);
        memcpy(key.data()+off,src,bytes);
    };
    uint32_t header[]={count,regs[VS_INPUT_MAP_LO],regs[VS_INPUT_MAP_HI],
                       unsigned(indices.size()),map.used};
    append(header,sizeof header);
    append(map.src,map.used);
    append(map.dst,map.used);
    append(&native,sizeof native);
    append(&vs.b,sizeof vs.b);
    append(vs.i,sizeof vs.i);

    for(unsigned i=0;i<count;i++) {
        const auto &a=loader.attrs[i];
        bool fixed=(loader.fixed_mask>>i)&1 || !a.data;
        uint32_t fmt=fixed ? 0 : (a.type<<8)|a.count;
        append(&fmt,sizeof fmt);
        if(fixed) {
            append(&fixed_attr[i],sizeof(Vec4));
            continue;
        }
        unsigned bytes=attr_type_size(a.type)*a.count;
        size_t pos=key.size();
        key.resize(pos+indices.size()*bytes);
        auto dst=key.data()+pos;
        auto gather=[&](unsigned width) {
            for(auto index:indices) {
                memcpy(dst,a.data+size_t(index)*a.stride,width);
                dst+=width;
            }
        };
        // Make small loads and stores visible to the AArch64 compiler.
        switch(bytes) {
        case 1: gather(1); break;
        case 2: gather(2); break;
        case 3: gather(3); break;
        case 4: gather(4); break;
        case 6: gather(6); break;
        case 8: gather(8); break;
        case 12: gather(12); break;
        case 16: gather(16); break;
        default: gather(bytes);
        }
    }
    uint32_t hash=fingerprint(key.data(),key.size(),0);
    for(unsigned n=0;n<live;n++) {
        auto &m=slots[(head-1-n)&255];
        if(m.hash==hash && m.unchanged() && m.key==key) return &m;
    }
    while(live==256 || total+indices.size()>131072) {
        auto &old=slots[(head-live)&255];
        total-=old.vertices->size();
        if(old.vertices->capacity()>1024 || old.key.capacity()>65536) old=MeshEntry{};
        --live;
    }
    auto &mesh=slots[head++&255];
    if(!mesh.vertices || !mesh.vertices.unique()) mesh.vertices=std::make_shared<std::vector<Vertex>>();
    else mesh.vertices->clear();
    mesh.hash=hash;
    mesh.key.swap(key);
    total+=indices.size();
    ++live;
    return &mesh;
}
