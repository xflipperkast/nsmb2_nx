// PICA state is constant within one draw. CRC only selects a slot; exact
// comparisons protect against collisions, including changes to uniforms.
struct ProgramSlot {
    ShaderSetup setup;
    uint64_t generation;
};
struct VertexSlot {
    uint64_t generation;
    uint32_t entry;
    Vec4 input[16], output[16];
};
static uint64_t generation, serial;
static Native native;

static uint32_t fingerprint(const void *src,size_t bytes,uint32_t seed=0) {
    auto p=static_cast<const unsigned char *>(src);
    while(bytes>=8) {
        uint64_t v;
        memcpy(&v,p,8);
        seed=__crc32d(seed,v);
        p+=8;
        bytes-=8;
    }
    while(bytes--) seed=__crc32b(seed,*p++);
    return seed;
}

static void select_program() {
    native=find_native(vs,regs[VS_ENTRY]&0xffff);
    if(native) return;
    static ProgramSlot slots[512];
    uint32_t index=fingerprint(&vs,sizeof vs)&511;
    auto &p=slots[index];
    if (!p.generation || memcmp(&vs,&p.setup,sizeof vs)) {
        memcpy(&p.setup,&vs,sizeof vs);
        p.generation=++serial;
    }
    generation=p.generation;
}

static void shade_cached(uint32_t entry,const Vec4 *in,Vec4 *out) {
    if(native) {
        native_vertices.fetch_add(1,std::memory_order_relaxed);
        native(vs,in,out);
        return;
    }
    other_vertices.fetch_add(1,std::memory_order_relaxed);
    static VertexSlot cache[32768];
    uint32_t key=fingerprint(in,sizeof(Vec4)*16,uint32_t(generation)^entry);
    auto &hit=cache[key&32767];
    if(hit.generation==generation && hit.entry==entry && !memcmp(hit.input,in,sizeof hit.input)) {
        memcpy(out,hit.output,sizeof hit.output);
        return;
    }
    run_shader(vs,entry,in,out);
    hit.generation=generation;
    hit.entry=entry;
    memcpy(hit.input,in,sizeof hit.input);
    memcpy(hit.output,out,sizeof hit.output);
}
