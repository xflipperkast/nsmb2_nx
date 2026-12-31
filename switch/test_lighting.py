'''Run test_lighting.cpp first, redirecting stdout to build/light_packets.bin.'''
from pathlib import Path
import struct
import moderngl as gl

ctx = gl.create_standalone_context(require=430)
ctx.simple_framebuffer((1,1)).use()
shader = Path("switch/native.vert").read_text().replace("#version 460", "#version 430\n#define MODEL_LIGHTS")
program = ctx.program(vertex_shader=shader, varyings=["light0", "light1"])
buffer = ctx.buffer(reserve=1<<24)
buffer.bind_to_storage_buffer(0)
indices = ctx.buffer(struct.pack("3I",512,513,514))
vao = ctx.vertex_array(program, [], index_buffer=indices, index_element_size=4)
result = ctx.buffer(reserve=96)
data = Path("build/light_packets.bin").read_bytes()
assert len(data)==256*8192
errors = []
for k in range(256):
    packet = data[k*8192:(k+1)*8192]
    for raw in (False, True):
        # Raw triangles carry clip W. Clipped triangles carry 1/W and
        # perspective-scaled attributes. Both produce the same lighting.
        case = bytearray(packet)
        if raw:
            struct.pack_into("I",case,130*4,24)
            for j in range(3):
                struct.pack_into("f",case,(134+15*j)*4,2.)
        else:
            for j in range(3):
                struct.pack_into("f",case,(135+13*j)*4,.5)
                start=(176+7*j)*4
                attrs=struct.unpack_from("7f",case,start)
                struct.pack_into("7f",case,start,*(x*.5 for x in attrs))
        buffer.write(case)
        vao.transform(result,mode=gl.POINTS,vertices=3)
        values = struct.unpack("24f",result.read())
        if not case[256*4]&16:
            case[256*4]|=128
            buffer.write(case)
            vao.transform(result,mode=gl.POINTS,vertices=3)
            diffuse=struct.unpack("24f",result.read())
            for j in range(0,24,8):
                assert diffuse[j:j+4]==values[j:j+4]
                assert not any(diffuse[j+4:j+8])
        errors.extend(abs(2*a-b) for a,b in zip(values,packet[32:56]))
print(len(errors),"channels, max error",max(errors),"differing",sum(x!=0 for x in errors))
assert max(errors)<=1
