"""Transform feedback for packets from test-shaders build/model_packets.bin."""
import math
from pathlib import Path
import struct
import moderngl as gl

ctx = gl.create_standalone_context(require=430)
ctx.simple_framebuffer((1,1)).use()
shader = Path("switch/native.vert").read_text().replace(
    "#version 460", "#version 430\n#define MODEL_LIGHTS\n#define INDEXED_MODEL")
program = ctx.program(vertex_shader=shader,varyings=["gl_Position","zwq","color","uv01"])
buffer = ctx.buffer(reserve=1<<24)
buffer.bind_to_storage_buffer(0)
indices = ctx.buffer(struct.pack("I",0))
address = ctx.buffer(struct.pack("I",96))
vertices = ctx.buffer(reserve=7*16)
vao = ctx.vertex_array(program,[
    (vertices,"3f 4x 3f 4x 4f 2f 8x 2f 8x 3f 4x 3f 4x",
     "modelPosition","modelNormal","modelTint","modelUV0","modelUV1","modelBones","modelWeights"),
    (address,"1u /i","modelAddress")],index_buffer=indices,index_element_size=4)
result = ctx.buffer(reserve=60)
data = Path("build/model_packets.bin").read_bytes()
assert len(data)%2144==0 and len(data)>600*2144
errors = [0.]*15
modes=set()
for k in range(0,len(data),2144):
    buffer.write(data[k:k+2048])
    vertices.write(data[k+484*4:k+2048])
    modes.add(struct.unpack_from("I",data,k+99*4)[0])
    vao.transform(result,mode=gl.POINTS,vertices=1)
    actual = struct.unpack("15f",result.read())
    # Bit 6 widens the horizontal field of view only for depth-tested
    # scenery. No other vertex output may change.
    state=struct.unpack_from("I",data,k+96*4)[0]
    buffer.write(struct.pack("I",64),offset=8*4)
    for depth in (1,4):
        buffer.write(struct.pack("I",depth),offset=(state+4)*4)
        vao.transform(result,mode=gl.POINTS,vertices=1)
        wide=struct.unpack("15f",result.read())
        assert wide[:1]+wide[2:]==actual[:1]+actual[2:]
        assert math.isclose(wide[1],actual[1]*(1 if depth==1 else 15/16),rel_tol=1e-6,abs_tol=1e-7)
    ref = struct.unpack_from("24f",data,k+2048)
    x,y,z,w=ref[:4]
    def snap(a,size):
        return (round((a/w+1)*size*8)/(size*8)-1)*w if w>0 else a
    expected=[snap(x,240),-snap(y,400),-z,w,z/w,1/w,0]+[v/w for v in ref[8:16]]
    for i,(a,b) in enumerate(zip(actual,expected)):
        assert math.isfinite(a) and math.isfinite(b),(k,i,a,b)
        errors[i]=max(errors[i],abs(a-b)/max(1,abs(b)))
print(len(data)//2144,"indexed vertices",len(modes),"modes",errors)
assert len(modes)==4
# One 1/16-pixel rounding step on either screen axis is acceptable.
assert max(errors[:2])<.001 and max(errors[2:])<.0005
