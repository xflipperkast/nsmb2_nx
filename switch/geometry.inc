// A native function fixes the program and swizzles. Compare all remaining
// shader inputs byte for byte, in the order of the unique vertex list.
// Index topology, clipping, lighting and textures are applied after reuse.
struct MeshEntry {
    std::vector<uint8_t> key;
    std::vector<Vertex> vertices;
};

static MeshEntry *match_mesh(const VertexLoader &loader,const OutputMap &map,
                             const std::vector<uint32_t> &indices) {
    unsigned count=(regs[VS_INPUT_CONFIG]&15)+1;
    if(count>12 || count>loader.attr_count || indices.size()>2048 || indices.size()<64) return nullptr;
    static MeshEntry slots[128];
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
    append(vs.f,sizeof vs.f);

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
        for(auto index:indices) {
            memcpy(dst,a.data+size_t(index)*a.stride,bytes);
            dst+=bytes;
        }
    }
    // Models with shared uniforms often start at the same vertex index.
    // Include their packed attributes when choosing the slot as well.
    unsigned slot=fingerprint(key.data(),key.size(),0);
    auto &mesh=slots[slot&127];
    if(mesh.key!=key) {
        mesh.key.swap(key);
        mesh.vertices.clear();
    }
    return &mesh;
}
