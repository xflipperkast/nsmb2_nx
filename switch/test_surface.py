"""Check the deko3d mesh inputs and both 16-bit tile converters on OpenGL."""
from array import array
import math
from pathlib import Path
import struct
import moderngl as gl

ctx = gl.create_standalone_context(require=430)
ctx.simple_framebuffer((1, 1)).use()
packet = ctx.buffer(reserve=1 << 24)
packet.bind_to_storage_buffer(0)
linear = ctx.buffer(reserve=1 << 23)
linear.bind_to_storage_buffer(1)
source = Path("switch/surface.comp").read_text().replace("#version 460", "#version 430")
load = ctx.compute_shader(source.replace("#version 430", "#version 430\n#define LOAD16"))
store = ctx.compute_shader(source)
for width, height in ((8, 8), (48, 80), (256, 416)):
    # Independent reference, one 16-bit pixel at a time.
    size = width * height
    planes = [array("H", ((i * 73 + salt) & 65535 for i in range(size))) for salt in (9, 222)]
    tiled = [array("H", [0]) * size for _ in planes]
    for y in range(height):
        row = height - 1 - y
        for x in range(width):
            morton = sum((((x >> k) & 1) + 2 * ((row >> k) & 1)) << (2 * k) for k in range(3))
            dest = ((row // 8) * (width // 8) + x // 8) * 64 + morton
            for i in range(2):
                tiled[i][dest] = planes[i][y * width + x]
    for depth in (0, 2):
        for skip in range(4):
            packet.write(struct.pack("9I", 9, 9 + size // 2, width, height, 2, 2, depth, 0, skip))
            packet.write(tiled[0].tobytes() + tiled[1].tobytes(), 36)
            linear.clear()
            load.run(width // 8, height // 8)
            ctx.memory_barrier()
            for i in range(2):
                expected = bytes(2 * size) if skip & (1 << i) or (i and not depth) else planes[i].tobytes()
                assert linear.read(size * 2, i << 22) == expected
        for i in range(2):
            linear.write(planes[i].tobytes(), i << 22)
        packet.write(bytes(size * 4), 36)
        store.run(width // 8, height // 8)
        ctx.memory_barrier()
        expected = tiled[0].tobytes() + (tiled[1].tobytes() if depth else bytes(size * 2))
        assert packet.read(size * 4, 36) == expected
print("30 surface load/store combinations passed")

source = Path("switch/native.vert").read_text().replace(
    "#version 460", "#version 430\n#define MODEL_LIGHTS\n#define SHADED_MESH")
program = ctx.program(vertex_shader=source, varyings=["gl_Position", "zwq", "color", "uv01", "uv2", "light0"])
vertices = ctx.buffer(reserve=96 * 3)
address = ctx.buffer(struct.pack("I", 96))
indices = ctx.buffer(struct.pack("4I", 2, 1, 0, 2))
vao = ctx.vertex_array(program, [
    (vertices, "4f 4f 4f 4f 1f 4x 3f 4x 2f", "meshPosition", "meshQuaternion", "meshColor",
     "meshUV", "meshQ", "meshView", "meshUV2"),
    (address, "1u /i", "modelAddress")], index_buffer=indices, index_element_size=4)
result = ctx.buffer(reserve=4 * 21 * 4)
data = Path("build/model_packets.bin").read_bytes()
assert len(data) % 2144 == 0 and len(data) > 600 * 2144
errors = [0.] * 21
for offset in range(0, len(data), 2144):
    packet.write(data[offset:offset+2048])
    ref = list(struct.unpack_from("24f", data, offset + 2048))
    # Eye-plane crossings take the CPU fallback in submit_shaded.
    ref[3] = abs(ref[3])
    for j in range(3):
        ref[16], ref[22], ref[23] = j + 1, j + 2, j + 3
        vertices.write(struct.pack("24f", *ref), 96 * j)
    vao.transform(result, mode=gl.POINTS, vertices=4)
    output = result.read()
    x, y, z, w = ref[:4]
    def snap(a, size):
        return (round((a / w + 1) * size * 8) / (size * 8) - 1) * w
    for i, j in enumerate((2, 1, 0, 2)):
        actual = struct.unpack_from("21f", output, 84 * i)
        expected = [snap(x, 240), -snap(y, 400), -z, w, z/w, 1/w, (j+1)/w]
        expected += [v / w for v in ref[8:16]] + [(j+2)/w, (j+3)/w] + [0.] * 4
        for k, (a, b) in enumerate(zip(actual, expected)):
            assert math.isfinite(a) and math.isfinite(b)
            errors[k] = max(errors[k], abs(a - b) / max(1., abs(b)))
print(len(data) // 2144 * 4, "indexed mesh outputs", errors)
assert max(errors[:2]) < .001 and max(errors[2:]) < .0005
