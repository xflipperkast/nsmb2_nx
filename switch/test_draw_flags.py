"""Compare actual generated fragment shaders to the generic sampler path on host GL."""
from array import array
from compile_tev import HOT, lit_material, variants
from pathlib import Path
import random
import sys
import moderngl as gl

out = Path(sys.argv[1])
ctx = gl.create_standalone_context(require=430)
rng = random.Random(159)
vert = """#version 430
layout(std430,binding=0) readonly buffer Memory {uint m[4194304];};
layout(location=7) flat out uvec4 material;
layout(location=8) flat out uvec2 extra;
layout(location=0) flat out uvec4 drawInfo;
layout(location=1) noperspective out vec3 zwq;
layout(location=2) noperspective out vec4 color;
layout(location=3) noperspective out vec4 uv01;
layout(location=4) noperspective out vec2 uv2;
layout(location=5) noperspective out vec4 light0;
layout(location=6) noperspective out vec4 light1;
void main(){
    uint i=uint(gl_VertexID), s=i*256u;
    vec2 p=vec2(i%32u,i/32u)+.5;
    gl_Position=vec4(p/16.-1.,2.*.31-1.,1.);
    drawInfo=uvec4(s,s+160u,m[s]>>10,m[s+1]);
    uint d=s+188u;
    material=uvec4(m[d],m[d+5],m[d+10],m[d+15]);
    extra=uvec2(m[d+20],m[d+25]);
    zwq=vec3(.31,.75,.44);
    color=vec4(p/50.,.28,.6);
    uv01=vec4(.17,.61,.41,.19);
    uv2=vec2(.31,.71);
    light0=vec4(72.,65.,37.,144.);
    light1=vec4(54.,24.,16.,7.);
}
"""
fb=ctx.simple_framebuffer((32,32))
fb.use()
ctx.enable(gl.DEPTH_TEST)
tex=[ctx.texture((8,8),4,rng.randbytes(256)) for _ in range(3)]
for i,t in enumerate(tex):
    t.filter=(gl.NEAREST,gl.NEAREST)
    t.use(i)
buf=ctx.buffer(reserve=1<<24)
buf.bind_to_storage_buffer(0)
def load(name):
    frag=(out/name).read_text().replace("#version 460","#version 430")
    return ctx.vertex_array(ctx.program(vertex_shader=vert,fragment_shader=frag),[])
def draw(vao):
    fb.clear(.1,.2,.3,.4,depth=1)
    vao.render(gl.POINTS,vertices=1024)
    return fb.read(components=4), fb.read(attachment=-1,components=1,dtype="f4")
# Check the actual indexed vertex shader before testing the fragment variants.
# Transform feedback retains all six packed colors, including high alpha bits.
def check_materials():
    shader=Path("switch/native.vert").read_text().replace("#version 460","#version 430")
    prog=ctx.program(vertex_shader=shader,varyings=["material","extra"])
    packet=array("I",[0])*4096
    packet[2]=packet[3]=32
    indices=array("I")
    expected=array("I")
    for stages in range(1,7):
        state=stages*256
        textures=state+32
        base=state+128
        packet[state]=stages
        packet[base]=state
        packet[base+1]=textures
        colors=[0xf0000080+stages*256+j for j in range(6)]
        for j,c in enumerate(colors):
            packet[textures+28+5*j]=c
        for corner in (2,1,0,2):
            indices.append((base<<2)|corner)
            expected.extend(colors[:stages]+[0]*(6-stages))
    buf.write(packet)
    result=ctx.buffer(reserve=len(expected)*4)
    elements=ctx.buffer(indices)
    vao=ctx.vertex_array(prog,[],index_buffer=elements,index_element_size=4)
    vao.transform(result,mode=gl.POINTS,vertices=len(indices))
    assert result.read()==expected.tobytes()
    for obj in (vao,elements,result,prog):
        obj.release()

check_materials()
general=load("SAMPLERS.glsl")
patterns=[tuple(int(x,16) for x in line.split()) for line in
          Path("switch/tev.txt").read_text().splitlines() if line.strip()]
words=array("I",(rng.getrandbits(32) for i in range(256*1024)))
for i in range(1024):
    s=i*256
    flags=rng.getrandbits(20)
    words[s]=flags<<10
    for bit,offset in [(16,6),(17,11),(18,10),(19,12),(14,13)]:
        words[s+offset]=(flags>>bit)&1
    words[s+2]=(flags>>3)&7
    words[s+3]=(flags>>6)&255
    words[s+22]=(flags>>15)&1
    words[s+23:s+27]=array("I",[5,4,12,17])
    for unit in range(3):
        words[s+160+8*unit]=(flags>>unit)&1
only_hot = '--hot' in sys.argv[2:] or '--direct-rgb' in sys.argv[2:]
only_lit = "--lit" in sys.argv[2:]
only_compact = "--compact" in sys.argv[2:]
for n in range(255*255+1):
    assert (n*32897)>>23 == n//255 and n*32897 < 2**31
tested=0
for number,pattern in enumerate(patterns*2):
    if only_hot: break
    if number==len(patterns):
        for s in range(0,len(words),256):
            words[s]&=~(3<<24)
            words[s+13]=words[s+22]=0
    if only_compact and number<len(patterns): continue
    if only_lit and (number<len(patterns) or lit_material(pattern) is None):
        continue
    for s in range(0,len(words),256):
        words[s]=(words[s]&~255)|(len(pattern)//4)
        for j in range(len(pattern)//4):
            start=s+184+5*j
            words[start:start+4]=array("I",pattern[j*4:j*4+4])
    buf.write(words)
    specialized=load(f"tev{number}.frag")
    assert draw(general)==draw(specialized),number
    specialized.release()
    tested+=1
assert tested==(0 if only_hot else 3 if only_lit else len(patterns)*(1 if only_compact else 2))
for mode,flags,index in variants(patterns):
    if only_lit or only_compact: break
    if "--direct-rgb" in sys.argv and mode not in (6,14,15,37,38,103,137,142,166): continue
    pattern=patterns[mode-1]
    for s in range(0,len(words),256):
        words[s]=flags<<10 | len(pattern)//4
        for bit,offset in [(16,6),(17,11),(18,10),(19,12),(14,13)]:
            words[s+offset]=(flags>>bit)&1
        words[s+2]=(flags>>3)&7
        words[s+3]=(flags>>6)&255
        words[s+22]=(flags>>15)&1
        for unit in range(3):
            words[s+160+8*unit]=(flags>>unit)&1
        for j in range(len(pattern)//4):
            start=s+184+5*j
            words[start:start+4]=array("I",pattern[j*4:j*4+4])
    buf.write(words)
    specialized=load(f"tev{index}.frag")
    expected=draw(general)
    assert expected==draw(specialized),(mode,flags)
    specialized.release()
    # OpenGL NDC spans [-1,1]. Match the .31 depth above with the
    # conventional viewport, allowing one unit of D24 rounding.
    specialized=load(f"tev{index+len(HOT)}.frag")
    rgba,z=draw(specialized)
    # Fixed-depth RGB uses native normalized math for nine materials.
    # The non-native path above still checks exact bytes for each mode.
    # Transparency, alpha testing and depth must agree on both paths.
    if mode in (6,14,15,37,38,103,137,142,166):
        assert rgba[3::4]==expected[0][3::4],(mode,flags)
        delta=max(abs(x-y) for x,y in zip(rgba,expected[0]))
        assert delta<={38:3,137:2}.get(mode,1),(mode,flags,delta)
    else:
        assert rgba==expected[0],(mode,flags)
    assert all(abs(a-b)<1.3e-7 for a,b in zip(array("f",z),array("f",expected[1]))),(mode,flags)
    tested+=1
    specialized.release()
    tested+=1
print(tested*1024,"fragment color and depth comparisons passed")
