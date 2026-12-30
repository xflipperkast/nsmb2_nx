#version 460
layout(std430,binding=0) readonly buffer Memory { uint m[4194304]; };
layout(location=0) flat out uint triangle;
layout(location=1) noperspective out vec3 bary;
void main() {
    uint i=uint(gl_VertexID)/3u, j=uint(gl_VertexID)%3u;
    uint base=m[7]+4*i;
    triangle=m[base];
    int packedXY=int(m[base+1+j]);
    vec2 p=vec2((packedXY<<16)>>16,packedXY>>16);
    vec2 clip=p/(8.*vec2(m[2],m[3]))-1.;
    gl_Position=vec4(clip.x,-clip.y,0.,1.);
    bary=vec3(j==0u,j==1u,j==2u);
}
