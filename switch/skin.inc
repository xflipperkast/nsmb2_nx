// Native model path for the European default vertex shader, PCs 427 and 433.
// Instruction numbers below refer to build/decompiled/model.pseudo.
// Each vector lane computes one output coordinate. Never contract multiply/add.
namespace skin {
using Float4 = float __attribute__((vector_size(16)));

static inline Float4 load(const Vec4 &v) {
    Float4 lanes;
    memcpy(&lanes,v.v,sizeof lanes);
    return lanes;
}
static inline void store(Vec4 &v,Float4 lanes) {
    memcpy(v.v,&lanes,sizeof lanes);
}

// Transpose once per draw so three row dot products become one vector chain.
// The fourth lane of an affine result is explicitly set by the caller.
struct Matrix {
    Float4 x,y,z,w;

    static Matrix rows(const Vec4 *r,bool projection=false) {
        auto column=[&](int c) {
            return Float4{r[0][c],r[1][c],r[2][c],projection?r[3][c]:0.f};
        };
        return {column(0),column(1),column(2),column(3)};
    }
    Float4 direction(Float4 v) const {
        return x*v[0]+y*v[1]+z*v[2];
    }
    Float4 position(Float4 v) const {
        return direction(v)+w;
    }
};

struct Draw {
    Matrix world,normal,view,projection,bone[20];
    unsigned uvSource[2];

    void prepare(const Vec4 *c) {
        world=Matrix::rows(c);
        normal=Matrix::rows(c+3);
        view=Matrix::rows(c+90);
        projection=Matrix::rows(c+86,true);
        for(unsigned i=0;i<20;i++) bone[i]=Matrix::rows(c+25+3*i);
        for(unsigned i=0;i<2;i++)
            uvSource[i]=c[10][i]==2 ? 2 : c[10][i]==1 ? 1 : 0;
    }
};

// Owned by the submitting thread. Workers only read it between run and join.
static Draw draw;

static inline bool boneIndex(float value,unsigned &id) {
    if(!(value>=0 && value<20)) return false;
    id=unsigned(value);
    return value==float(id);
}

// PCs 368-375 select the UV stream. The original matrix uses xywz order.
static inline Float4 texture(const Vec4 *c,const Vec4 *in,unsigned unit) {
    unsigned src=draw.uvSource[unit];
    Float4 uv=load(in[4+src])*c[8][src];
    auto row=[&](const Vec4 &m) {
        return m[0]*uv[0]+m[1]*uv[1]+m[3]+m[2];
    };
    return Float4{row(c[11+3*unit]),row(c[12+3*unit]),0,0};
}

template<bool smooth,bool twoUV,auto Original>
static void transform(const ShaderSetup &s,const Vec4 *in,Vec4 *out,uint8_t *reads) {
    const auto *c=s.f;
    const auto &scale=c[7];
    // PCs 34-75 and 150-178. The first two smooth influences always run.
    unsigned ids[3];
    unsigned count=smooth ? (in[8][2]!=0 ? 3 : 2) : 1;
    for(unsigned i=0;i<count;i++) {
        if(!boneIndex(in[7][i],ids[i])) return Original(s,in,out,reads);
    }
    Float4 position=load(in[0])*scale[0]+load(c[6]);
    Float4 normal=load(in[1])*scale[1];
    Float4 point{},direction{};
    for(unsigned i=0;i<count;i++) {
        unsigned id=ids[i];
        memset(reads+25+3*id,1,3);
        const Matrix &bone=draw.bone[id];
        if constexpr(smooth) {
            float weight=c[8][3]*in[8][i];
            point=bone.position(position)*weight+point;
            direction=bone.direction(normal)*weight+direction;
        } else {
            point=bone.position(position);
            direction=bone.direction(normal);
        }
    }

    // Stereo correction (217-221) precedes the view transform.
    Float4 world=draw.world.position(point);
    float depth=c[81][0]+world[2];
    world[0]=(1.f/depth)*(-c[80][0]+depth)*c[80][1]+world[0];
    Float4 eye=draw.view.position(world);
    eye[3]=1;
    store(out[2],-eye);
    Float4 clip=draw.projection.position(eye);
    if(clip[0]>-clip[3] && clip[0]<c[95][2]*-clip[3]) clip[0]=-clip[3];
    store(out[0],clip);

    // Normal to lighting quaternion (222-238). Preserve the exceptional
    // negative-Z pole and the remaining temporary components used by UV1.
    Float4 n=draw.normal.direction(direction);
    Float4 squares=n*n;
    n*=1.f/std::sqrt(squares[0]+squares[1]+squares[2]);
    float halfAngle=c[94][2]*(1.f+n[2]);
    float inv=1.f/std::sqrt(halfAngle);
    if(0.f>=halfAngle) out[1]={{1,0,0,0}};
    else out[1]={{c[94][2]*n[0]*inv,c[94][2]*n[1]*inv,1.f/inv,0}};

    // PCs 315-330. These modes have vertex alpha and no hemisphere light.
    Float4 color=load(c[21]);
    if(scale[3]!=0) {
        Float4 tint=load(in[3])*scale[3];
        color=Float4{c[20][3],c[20][3],c[20][3],c[21][3]}*tint;
    }
    store(out[3],color<0.f ? Float4{} : color);
    store(out[4],texture(c,in,0));
    if constexpr(twoUV) {
        auto uv=texture(c,in,1);
        uv[2]=uv[3]=inv;
        store(out[5],uv);
    }
}
} // namespace skin

// The generator verifies the original code and swizzle tables. The selected
// pointer additionally fixes the entry point and every boolean uniform.
Native prepare_skin(Native original,const ShaderSetup &s,uint8_t *reads) {
    Native fast=nullptr;
    bool twoUV=false;
    switch(s.b) {
    case 0xa683:
        if(original==checked<lib8_427<false,0xa683>,lib8_427<true>>)
            fast=checked<skin::transform<true,true,lib8_427<false,0xa683>>,lib8_427<true>>;
        twoUV=true;
        break;
    case 0xa685:
        if(original==checked<lib8_427<false,0xa685>,lib8_427<true>>)
            fast=checked<skin::transform<false,true,lib8_427<false,0xa685>>,lib8_427<true>>;
        twoUV=true;
        break;
    case 0x8285:
        if(original==checked<lib8_433<false,0x8285>,lib8_433<true>>)
            fast=checked<skin::transform<false,false,lib8_433<false,0x8285>>,lib8_433<true>>;
        break;
    case 0x8283:
        if(original==checked<lib8_433<false,0x8283>,lib8_433<true>>)
            fast=checked<skin::transform<true,false,lib8_433<false,0x8283>>,lib8_433<true>>;
        break;
    }
    if(!fast) return original;
    const auto *c=s.f;
    constexpr Vec4 constants={{0,1,2,3}};
    if(memcmp(c+93,&constants,sizeof constants) || c[7][1]==0 || c[7][2]!=0) return original;
    // The GPU path only needs the specialization check, not a CPU
    // transpose of the palette and camera matrices.
    if(!reads) return fast;
    // Include every guard and every matrix consumed by the selected path.
    memset(reads,1,9);
    memset(reads+10,1,3);
    if(twoUV) memset(reads+14,1,2);
    memset(reads+20,1,2);
    memset(reads+80,1,2);
    memset(reads+86,1,10);
    skin::draw.prepare(c);
    return fast;
}
