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
void main() {
    uint t=uint(gl_VertexID)>>2, j=uint(gl_VertexID)&3u;
    uint v=t+6+j*13;
    drawInfo=uvec4(m[t],m[t+1],m[m[t]]>>10,m[m[t]+1]);
    uint d=drawInfo.y+28u;
    uint stages=m[drawInfo.x]&255u;
    material=uvec4(m[d],stages>1u?m[d+5]:0u,stages>2u?m[d+10]:0u,stages>3u?m[d+15]:0u);
    extra=uvec2(stages>4u?m[d+20]:0u,stages>5u?m[d+25]:0u);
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
        light0=light1=vec4(0);
        if(m[drawInfo.x+12]!=0) {
            light0=unpackUnorm4x8(m[t+48+2*j])*(255.*q);
            light1=unpackUnorm4x8(m[t+49+2*j])*(255.*q);
        }
        return;
    }
    int packedXY=int(m[t+3+j]);
    vec2 p=vec2((packedXY<<16)>>16,packedXY>>16);
    vec2 clip=p/(8.*vec2(m[2],m[3]))-1.;
    gl_Position=vec4(clip.x,-clip.y,0.,1.);
    zwq=uintBitsToFloat(uvec3(m[v],m[v+1],m[v+12]));
    color=load4(v+2);
    uv01=load4(v+6);
    uv2=uintBitsToFloat(uvec2(m[v+10],m[v+11]));
    light0=light1=vec4(0);
    if(m[drawInfo.x+12]!=0) {
        light0=unpackUnorm4x8(m[t+45+2*j])*(255.*zwq.y);
        light1=unpackUnorm4x8(m[t+46+2*j])*(255.*zwq.y);
    }
}
