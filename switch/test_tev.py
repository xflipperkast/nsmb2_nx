"""Optional host GL 4.3 differential test. Requires moderngl."""
from array import array
from pathlib import Path
import random

import moderngl
from compile_tev import stages

patterns = [tuple(int(x, 16) for x in line.split())
            for line in Path("switch/tev.txt").read_text().splitlines() if line.strip()]
ids, glsl = stages(patterns)
source = Path("switch/raster.comp").read_text()
shader = """#version 430
layout(local_size_x=64) in;
layout(std430,binding=0) buffer Memory {uint m[];};
uint wordAt(uint pos) { return m[pos]; }
""" + source[source.index("ivec4 unpack8"):source.index("int ex5")]
shader += source[source.index("ivec4 diffuse"):source.index("ivec4 factor")]
shader += """
void main(){
    uint s=gl_GlobalInvocationID.x*64u,d=s,mode=m[s+2];
    ivec4 primary=unpack8(m[s+3]),t0=unpack8(m[s+4]),t1=unpack8(m[s+5]),t2=unpack8(m[s+6]);
    diffuse=unpack8(m[s+7]); specular=unpack8(m[s+8]);
"""
shader += source[source.index("    ivec4 prev=ivec4"):source.index("    uint mode=wordAt")]
shader += source[source.index("for(uint j=0;j<min(wordAt(s)"):source.index("    if(!pass(wordAt(s+2)")]
shader += """
    ivec4 expected=prev;
    prev=ivec4(0); buf=unpack8(m[s+1]); nextBuf=buf;
""" + glsl + """
    m[s+63]=uint(any(notEqual(prev,expected)));
}
"""
ctx = moderngl.create_standalone_context(require=430)
kernel = ctx.compute_shader(shader)
rng = random.Random(331)
words = array("I")
for index, pattern in zip(ids, patterns):
    for case in range(256):
        block = [rng.getrandbits(32) for i in range(64)]
        block[0], block[2] = len(pattern)//4, index
        for i in range(block[0]):
            block[24+i*5:28+i*5] = pattern[i*4:i*4+4]
        words.extend(block)
buf = ctx.buffer(words)
buf.bind_to_storage_buffer(0)
kernel.run(len(words)//4096)
ctx.memory_barrier()
errors = array("I", buf.read())[63::64]
for i, error in enumerate(errors):
    assert not error, (i//256, i%256)
print(len(errors), "shader comparisons passed")
