#version 460
layout(std430,binding=0) readonly buffer Memory { uint m[4194304]; };
layout(location=0) flat out uvec2 drawInfo;
layout(location=1) noperspective out vec3 zwq;
layout(location=2) noperspective out vec4 color;
layout(location=3) noperspective out vec4 uv01;
layout(location=4) noperspective out vec2 uv2;
layout(location=5) noperspective out vec4 light0;
layout(location=6) noperspective out vec4 light1;
vec4 load4(uint v) {
    return uintBitsToFloat(uvec4(m[v],m[v+1],m[v+2],m[v+3]));
}
void main() {
    uint i=uint(gl_VertexID)/3u, j=uint(gl_VertexID)%3u;
    uint base=m[7]+4*i;
    uint t=m[base]&0x7fffffffu,v=t+2+j*13;
    drawInfo=uvec2(m[t],m[t+1]);
    if((m[base]&0x80000000u)!=0u) {
        uint viewport=m[base+1];
        v=t+2+j*15;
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
            light0=unpackUnorm4x8(m[t+47+2*j])*(255.*q);
            light1=unpackUnorm4x8(m[t+48+2*j])*(255.*q);
        }
        return;
    }
    int packedXY=int(m[base+1+j]);
    vec2 p=vec2((packedXY<<16)>>16,packedXY>>16);
    vec2 clip=p/(8.*vec2(m[2],m[3]))-1.;
    gl_Position=vec4(clip.x,-clip.y,0.,1.);
    zwq=uintBitsToFloat(uvec3(m[v],m[v+1],m[v+12]));
    color=load4(v+2);
    uv01=load4(v+6);
    uv2=uintBitsToFloat(uvec2(m[v+10],m[v+11]));
    light0=light1=vec4(0);
    if(m[drawInfo.x+12]!=0) {
        light0=unpackUnorm4x8(m[t+41+2*j])*(255.*zwq.y);
        light1=unpackUnorm4x8(m[t+42+2*j])*(255.*zwq.y);
    }
}
