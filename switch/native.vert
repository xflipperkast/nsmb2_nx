#version 460
layout(std430,binding=0) readonly buffer Memory { uint m[4194304]; };
layout(location=0) flat out uvec4 drawInfo;
layout(location=1) noperspective out vec3 zwq;
layout(location=2) noperspective out vec4 color;
layout(location=3) noperspective out vec4 uv01;
layout(location=4) noperspective out vec2 uv2;
layout(location=5) noperspective out vec4 light0;
layout(location=6) noperspective out vec4 light1;
layout(location=7) flat out uvec4 material;
layout(location=8) flat out uvec2 extra;
vec4 load4(uint v) {
    return uintBitsToFloat(uvec4(m[v],m[v+1],m[v+2],m[v+3]));
}
#ifdef MODEL_LIGHTS
vec3 load3(uint p) {
    return uintBitsToFloat(uvec3(m[p],m[p+1],m[p+2]));
}
vec3 unitVector(vec3 v) {
    float len=length(v);
    return len>0. ? v/len : v;
}
// Distribution, reflection and Fresnel use the game's signed slopes.
float curve(uint p,vec4 inputs,float spot,bool twoSided,float missing) {
    uint descriptor=m[p];
    if(descriptor==0u) return missing;
    uint channel=descriptor&7u;
    float x=channel==4u ? spot : inputs[channel&3u];
    float coord;
    int index;
    if((descriptor&8u)!=0u) {
        coord=256.*(twoSided ? abs(x) : max(x,0.));
        index=int(clamp(floor(coord),0.,255.));
    } else {
        coord=128.*x;
        index=int(clamp(floor(coord),-128.,127.));
    }
    uint entry=m[(descriptor>>4)+(uint(index)&255u)];
    float slope=float((entry>>12)&2047u)/2047.;
    if((entry&8388608u)!=0u) slope=-slope;
    return uintBitsToFloat(m[p+1])*(float(entry&4095u)/4095.+slope*(coord-float(index)));
}
// Reconstruct the rotated Z axis from the model's lighting quaternion.
void shadeModel(uint p,vec4 q,vec3 view,float invW) {
    float len=length(q);
    if(len>0.) q/=len;
    vec3 n=vec3(0,0,1)+2.*cross(q.xyz,vec3(q.y,-q.x,q.w));
    vec3 eye=unitVector(view);
    vec3 diffuse=vec3(0),specular=vec3(0);
    uint flags=m[p],count=flags&15u;
    // When only primary RGB and opaque alpha reach the combiner,
    // skip half vectors, specular lobes and all six LUT reads.
    if((flags&128u)!=0u) {
        for(uint i=0u;i<count;i++) {
            uint a=p+16u+19u*i;
            uint mode=m[a];
            vec3 l=unitVector(load3(a+1)+((mode&1u)!=0u ? vec3(0) : view));
            float nl=dot(l,n);
            diffuse+=load3(a+7)*((mode&2u)!=0u ? abs(nl) : max(nl,0.))+load3(a+4);
        }
        light0=floor(clamp(vec4(diffuse+load3(p+1),1.),0.,1.)*255.)*invW;
        light1=vec4(0);
        return;
    }
    float fresnel=1.;
    for(uint i=0u;i<count;i++) {
        uint a=p+16u+19u*i;
        uint mode=m[a];
        bool twoSided=(mode&2u)!=0u;
        vec3 l=unitVector(load3(a+1)+((mode&1u)!=0u ? vec3(0) : view));
        vec3 h=eye+l,hn=unitVector(h);
        float nl=dot(l,n),spot=dot(l,load3(a+16));
        vec4 inputs=vec4(dot(n,hn),dot(eye,hn),dot(n,eye),nl);
        nl=twoSided ? abs(nl) : max(nl,0.);
        diffuse+=load3(a+7)*nl+load3(a+4);
        float d0=curve(p+4,inputs,spot,twoSided,1.);
        float d1=curve(p+6,inputs,spot,twoSided,1.);
        float red=curve(p+8,inputs,spot,twoSided,1.);
        vec3 refl=vec3(red,curve(p+10,inputs,spot,twoSided,red),curve(p+12,inputs,spot,twoSided,red));
        vec3 s0=load3(a+10)*d0,s1=refl*load3(a+13)*d1;
        float g=dot(h,h);
        g=g==0. ? 0. : min(nl/g,1.);
        if((mode&4u)!=0u) s0*=g;
        if((mode&8u)!=0u) s1*=g;
        if((flags&64u)==0u || nl!=0.) specular+=s0+s1;
        if(i+1u==count) fresnel=curve(p+14,inputs,spot,twoSided,1.);
    }
    light0=floor(clamp(vec4(diffuse+load3(p+1),(flags&16u)!=0u?fresnel:1.),0.,1.)*255.)*invW;
    light1=floor(clamp(vec4(specular,(flags&32u)!=0u?fresnel:1.),0.,1.)*255.)*invW;
}
#endif
#ifdef INDEXED_MODEL
layout(location=0) in vec3 modelPosition;
layout(location=1) in vec3 modelNormal;
layout(location=2) in vec4 modelTint;
layout(location=3) in vec2 modelUV0;
layout(location=4) in vec2 modelUV1;
layout(location=5) in vec3 modelBones;
layout(location=6) in vec3 modelWeights;
layout(location=7) in uint modelAddress;

// All matrix rows are stored in the same order as the model's uniforms.
vec3 transformRows(uint p,vec3 v,float w) {
    vec4 a=load4(p),b=load4(p+4),c=load4(p+8);
    precise vec3 result=vec3(a.x,b.x,c.x)*v.x+vec3(a.y,b.y,c.y)*v.y+
                        vec3(a.z,b.z,c.z)*v.z+vec3(a.w,b.w,c.w)*w;
    return result;
}
void influence(uint c,uint index,vec3 pos,vec3 n,float weight,
               inout vec3 point,inout vec3 direction) {
    uint bone=c+100u+12u*index;
    point+=transformRows(bone,pos,1.)*weight;
    direction+=transformRows(bone,n,0.)*weight;
}
vec2 modelUV(uint row,vec2 uv,float source,vec3 scale) {
    uv*=source==2. ? scale.z : source==1. ? scale.y : scale.x;
    vec4 a=load4(row),b=load4(row+4);
    return vec2(a.x,b.x)*uv.x+vec2(a.y,b.y)*uv.y+vec2(a.w,b.w)+vec2(a.z,b.z);
}

void transformModel(uint t) {
    uint c=t+4,mode=m[t+3];
    vec4 scale=load4(c+28),factor=load4(c+32);
    vec3 pos=modelPosition*scale.x+load3(c+24);
    vec3 normal=modelNormal*scale.y;
    uvec3 ids=uvec3(clamp(modelBones,0.,19.));
    vec3 point=vec3(0),direction=vec3(0);
    if((mode&2u)!=0u) {
        vec3 weights=modelWeights*factor.w;
        influence(c,ids.x,pos,normal,weights.x,point,direction);
        influence(c,ids.y,pos,normal,weights.y,point,direction);
        if(weights.z!=0.) influence(c,ids.z,pos,normal,weights.z,point,direction);
    } else influence(c,ids.x,pos,normal,1.,point,direction);

    vec3 world=transformRows(c,point,1.);
    vec2 stereo=load4(c+320).xy;
    float depth=uintBitsToFloat(m[c+324])+world.z;
    world.x+=(1./depth)*(depth-stereo.x)*stereo.y;
    vec3 eye=transformRows(c+360,world,1.);
    vec4 row=load4(c+356);
    precise vec4 clip=vec4(transformRows(c+344,eye,1.),row.x*eye.x+row.y*eye.y+row.z*eye.z+row.w);
    if(clip.x>-clip.w && clip.x<uintBitsToFloat(m[c+382])*(-clip.w)) clip.x=-clip.w;

    // Keep homogeneous W for hardware clipping. The fragment programs use
    // noperspective varyings divided by W and the game's own depth mapping.
    uint viewport=m[t+2];
    float q=1./clip.w;
    vec2 size=2.*load4(viewport).xy;
    vec2 xy=clip.xy;
    if(clip.w>1.e-5) xy=(round((clip.xy*q+1.)*size*8.)/(size*8.)-1.)*clip.w;
    gl_Position=vec4(xy.x,-xy.y,-clip.z,clip.w);
    zwq=vec3(uintBitsToFloat(m[viewport+5])+clip.z*q*uintBitsToFloat(m[viewport+4]),q,0.);
    vec4 base=load4(c+84);
    if(scale.w!=0.) base=vec4(vec3(uintBitsToFloat(m[c+83])),base.w)*(modelTint*scale.w);
    color=clamp(base,0.,1.)*q;
    vec4 tex=vec4(modelUV0,modelUV1);
    vec2 src=load4(c+40).xy;
    uv01=vec4(modelUV(c+44,tex.xy,src.x,factor.xyz),vec2(0));
    if((mode&1024u)!=0u) uv01.zw=modelUV(c+56,tex.zw,src.y,factor.xyz);
    uv01*=q;
    uv2=vec2(0);
    light0=light1=vec4(0);
    uint lights=m[drawInfo.x+12];
    if(lights>1u) {
        vec3 n=unitVector(transformRows(c+12,direction,0.));
        float halfScale=uintBitsToFloat(m[c+378]);
        float angle=halfScale*(1.+n.z);
        vec4 quat=vec4(1,0,0,0);
        if(angle>0.) {
            float inv=inversesqrt(angle);
            quat=vec4(halfScale*n.xy*inv,1./inv,0.);
        }
        shadeModel(lights,quat,-eye,q);
    }
}
#endif
#ifdef SHADED_MESH
// The generic PICA vertex programs already supplied the clip coordinates.
// Fetch each unique output once through the native indexed input assembler.
layout(location=0) in vec4 meshPosition;
layout(location=1) in vec4 meshQuaternion;
layout(location=2) in vec4 meshColor;
layout(location=3) in vec4 meshUV;
layout(location=4) in float meshQ;
layout(location=5) in vec3 meshView;
layout(location=6) in vec2 meshUV2;
layout(location=7) in uint modelAddress;
void transformMesh(uint t) {
    vec4 clip=meshPosition;
    uint viewport=m[t+2];
    float q=1./clip.w;
    vec2 size=2.*load4(viewport).xy;
    vec2 xy=(round((clip.xy*q+1.)*size*8.)/(size*8.)-1.)*clip.w;
    gl_Position=vec4(xy.x,-xy.y,-clip.z,clip.w);
    zwq=vec3(uintBitsToFloat(m[viewport+5])+clip.z*q*uintBitsToFloat(m[viewport+4]),q,meshQ*q);
    color=meshColor*q;
    uv01=meshUV*q;
    uv2=meshUV2*q;
    light0=light1=vec4(0);
    uint lights=m[drawInfo.x+12];
    if(lights>1u) shadeModel(lights,meshQuaternion,meshView,q);
}
#endif
void main() {
#if defined(INDEXED_MODEL) || defined(SHADED_MESH)
    uint t=modelAddress;
#else
    uint t=uint(gl_VertexID)>>2, j=uint(gl_VertexID)&3u;
    uint v=t+6+j*13;
#endif
    drawInfo=uvec4(m[t],m[t+1],m[m[t]]>>10,m[m[t]+1]);
    uint d=drawInfo.y+28u;
    uint stages=m[drawInfo.x]&255u;
    material=uvec4(m[d],stages>1u?m[d+5]:0u,stages>2u?m[d+10]:0u,stages>3u?m[d+15]:0u);
    extra=uvec2(stages>4u?m[d+20]:0u,stages>5u?m[d+25]:0u);
    #ifdef SHADED_MESH
    transformMesh(t);
    #elif defined(INDEXED_MODEL)
    transformModel(t);
    #else
    if(m[t+2]!=0u) {
        uint viewport=m[t+2];
        v=t+3+j*15;
        vec4 pos=load4(v),vp=load4(viewport);
        float q=1./pos.w;
        vec2 screen=(pos.xy*q+1.)*vp.xy+vp.zw;
        vec2 ndc=round(screen*16.)/(8.*vec2(m[2],m[3]))-1.;
        gl_Position=vec4(ndc.x,-ndc.y,0.,1.);
        zwq=vec3(uintBitsToFloat(m[viewport+5])+pos.z*q*uintBitsToFloat(m[viewport+4]),
                 q,uintBitsToFloat(m[v+14])*q);
        color=load4(v+4)*q;
        uv01=load4(v+8)*q;
        uv2=uintBitsToFloat(uvec2(m[v+12],m[v+13]))*q;
    } else {
        int packedXY=int(m[t+3+j]);
        vec2 p=vec2((packedXY<<16)>>16,packedXY>>16);
        vec2 clip=p/(8.*vec2(m[2],m[3]))-1.;
        gl_Position=vec4(clip.x,-clip.y,0.,1.);
        zwq=uintBitsToFloat(uvec3(m[v],m[v+1],m[v+12]));
        color=load4(v+2);
        uv01=load4(v+6);
        uv2=uintBitsToFloat(uvec2(m[v+10],m[v+11]));
    }
    // Expanded triangles have unit W and already carry window depth.
    // Hardware depth clamp handles values outside the viewport.
    gl_Position.z=zwq.x;
    uint lights=m[drawInfo.x+12];
#ifdef MODEL_LIGHTS
    uint a=t+48+7*j;
    float restore=m[t+2]!=0u ? 1. : 1./zwq.y;
    shadeModel(lights,load4(a)*restore,load3(a+4)*restore,zwq.y);
#else
    light0=light1=vec4(0);
    if(lights==1u) {
        uint a=t+(m[t+2]!=0u ? 48u : 45u)+2*j;
        light0=unpackUnorm4x8(m[a])*(255.*zwq.y);
        light1=unpackUnorm4x8(m[a+1])*(255.*zwq.y);
    }
#endif
#endif
    // The top LCD is rotated. (400/240)/(16/9) = 15/16.
    // Transform before hardware clipping, preserving depth, W and the
    // vertical field of view. Full-screen fills use depth Always.
    if((m[8]&64u)!=0u && m[drawInfo.x+4]!=1u) {
#if defined(INDEXED_MODEL) || defined(SHADED_MESH)
        gl_Position.y*=0.9375;
#else
        // Expanded vertices use the padded 416-row viewport. Its visible
        // center is row 200, not the midpoint of the allocation.
        const float center=1.-400./416.;
        gl_Position.y=center+(gl_Position.y-center)*0.9375;
#endif
    }

}
