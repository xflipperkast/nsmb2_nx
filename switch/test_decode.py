"""Compare every native tile format with the original GLSL texture reader."""
from array import array
from pathlib import Path
import random

import moderngl

source=Path("switch/raster.comp").read_text()
shader="""#version 430
layout(local_size_x=8,local_size_y=8) in;
layout(std430,binding=0) buffer Memory {uint m[];};
uint wordAt(uint p) {return m[p];}
""" + source[source.index("uint morton"):source.index("ivec4 sampleUnit")]
shader+="""
void main() {
    uint d=gl_WorkGroupID.z*8u;
    uvec2 xy=gl_GlobalInvocationID.xy;
    uint tile=(3u-xy.y/8u)*8u+xy.x/8u;
    uint field=m[d+3];
    uvec4 job=uvec4((field<<24)|(field<12u?m[d]+tile*m[d+6]:d),0,0,64);
""" + source[source.index("    uint base=job.x&"):source.index("    rgba[job.y+gob")]
shader+="""
    ivec4 reference=fetchTexel(d,ivec2(xy));
    m[32768u+field*2048u+xy.y*64u+xy.x]=uint(any(notEqual(pixel,reference))) |
        ((gob+within)<<1);
}
"""
ctx=moderngl.create_standalone_context(require=430)
kernel=ctx.compute_shader(shader)
rng=random.Random(920)
data=array("I",(rng.getrandbits(32) for i in range(65536)))
for fmt,step in enumerate([64,48,32,32,32,32,32,16,16,16,8,8,8,16]):
    data[8*fmt:8*fmt+8]=array("I",[128+2048*fmt,64,32,fmt,fmt%8,(fmt+2)%8,step,0])
buf=ctx.buffer(data)
buf.bind_to_storage_buffer(0)
kernel.run(8,4,14)
ctx.memory_barrier()
errors=array("I",buf.read())[32768:32768+14*2048]
for i,error in enumerate(errors):
    y,x=divmod(i%2048,64)
    # Independent byte address in a 64-byte by 8-row NVIDIA GOB.
    byte=x*4
    address=(y//8*4+byte//64)*512+(byte%64//32)*256+(y%8//2)*64+(byte%32//16)*32+(y%2)*16+byte%16
    assert error==address//2,divmod(i,2048)
print(len(errors),"texture pixel comparisons passed")
