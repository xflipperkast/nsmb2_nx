"""Recover model shader routines and material expressions from the local build."""
from pathlib import Path
import re
import struct
from native_shader import libraries, emit_alu
from compile_tev import program


def symbols(data, base):
    def read(offset, fmt):
        return struct.unpack_from("<"+fmt, data, base+offset)
    lab, count, _, _, table, num, text, size = read(32, "8I")
    strings = data[base+text:base+text+size]
    def name(offset):
        return strings[offset:].split(b"\0", 1)[0].decode("ascii").split(".")[0]
    labels = {}
    for i in range(count):
        _, pc, length, off = read(lab+16*i, "4I")
        if length != 0xffffffff:
            labels[pc] = (name(off).removeprefix("l_"), length)
    regs = {}
    for i in range(num):
        off, start, end = read(table+8*i, "IHH")
        for r in range(start, end+1):
            regs[r] = name(off) + (f"[{r-start}]" if start != end else "")
    return labels, regs


def readable(ins, desc, regs):
    # Reuse the production lowering, keeping parallel destination assignment.
    stmt = emit_alu(ins, desc)
    uniform = re.search(r"uniform\((\d+)(.*?)\);", stmt)
    if uniform:
        idx, off = uniform.groups()
        key = int(idx)+16
        symbol = regs.get(key, f"c[{idx}]")
        if off:
            symbol = f"c[{idx}{off} /* {symbol} */]"
        stmt = stmt.replace("u.v[", symbol+".v[")
    stmt = re.sub(r"in\[(\d+)\]", lambda m: regs.get(int(m[1]),m[0]),stmt)
    stmt = re.sub(r"\.v\[(\d)\]",lambda m:"."+"xyzw"[int(m[1])],stmt)
    stmt = re.sub(r"r(\d+)_(\d)",lambda m:f"r{int(m[1])-16}."+"xyzw"[int(m[2])],stmt)
    stmt = re.sub(r"product\(([^(),]+),([^(),]+)\)",r"\1 * \2",stmt)
    dot = re.search(r"const float dot=(.*?);",stmt)
    values = re.findall(r"const float v\d=(.*?);", stmt)
    targets = re.findall(r"((?:out\[\d+\]|r\d+)\.[xyzw])=v\d;",stmt)
    if targets:
        value = dot[1] if dot else ", ".join(values)
        return targets[0][:-1]+"".join(t[-1] for t in targets)+" = "+value+";"
    return re.sub(r"const Vec4 &u=.*?; ", "", stmt[2:-2])


def condition(ins):
    x = "cc.x" if ins >> 25 & 1 else "!cc.x"
    y = "cc.y" if ins >> 24 & 1 else "!cc.y"
    return (x+" || "+y, x+" && "+y, x, y)[ins >> 22 & 3]

def recover():
    path = Path("extracted/NSMB2-EUR.cxi")
    blob = path.read_bytes()
    code, desc, entries = next(lib for lib in libraries(path) if lib[2]==[0,427,433,438])
    base = blob.index(struct.pack("<12I",*code[:12]))
    start = blob.rindex(b"DVLB",0,base)
    labels, regs = symbols(blob, start+struct.unpack_from("<I",blob,start+8)[0])
    called = {(x>>10)&4095 for x in code if x>>26 in (36,37,38)}
    roots = {pc:labels[pc] for pc in called}
    for pc in entries:
        roots[pc] = (f"model_{pc}",code.index(0x88000000,pc)+1-pc)
    jumps = {(x>>10)&4095 for x in code if x>>26 in (44,45)}
    def block(pc,end,pad):
        while pc<end:
            if pc in jumps:
                yield f"L{pc}:"
            ins = code[pc]
            op = ins >> 26
            dest, n = ins>>10 & 4095, ins&255
            flag = (ins>>22)&15
            bit = regs.get(120+flag,f"bool[{flag}]")
            prefix = f"{pc:03}  "+pad
            if op < 32 or op >= 46:
                d = desc[ins & (31 if op >= 48 else 127)]
                yield prefix+readable(ins,d,regs).replace("cond[0]","cc.x").replace("cond[1]","cc.y")
            elif op in (36,37,38):
                name, length = roots[dest]
                assert length == n
                guard = ("",f"if ({condition(ins)}) ",f"if ({bit}) ")[op-36]
                yield prefix+guard+name+"();"
            elif op in (39,40):
                test = bit if op==39 else condition(ins)
                yield prefix+"if ("+test+") {"
                yield from block(pc+1,dest,pad+"    ")
                if n:
                    yield "     "+pad+"} else {"
                    yield from block(dest,dest+n,pad+"    ")
                yield "     "+pad+"}"
                pc = dest+n
                continue
            elif op in (44,45):
                test = condition(ins) if op==44 else ("!" if n&1 else "")+bit
                yield prefix+f"if ({test}) goto L{dest};"
            elif op==34:
                yield prefix+"return;"
            else:
                assert op==33
            pc+=1
    yield "// DVLB in local CXI at "+hex(start)+". DVLE labels are used where present."
    yield "// Float constants are addressed as c[0..95], numbered from the first float uniform."
    for pc in (427,433):
        for bits in ((0xa683,0xa685,0xa605,0x2685) if pc==427 else (0x8285,0x8281,0x8283,0x0285,0x0205)):
            flags = [regs.get(120+i,f"bool[{i}]") for i in range(16) if bits>>i & 1]
            yield f"// model_{pc} 0x{bits:04x} enabled: "+", ".join(flags)
    yield "// Pseudocode. Numbers are instruction addresses. Registers are shared by all routines."
    yield "// c = float uniforms, addr = palette indices. A single dot result broadcasts to its destinations."
    yield "// compare modes 0..5 are ==, !=, <, <=, >, >=. Modes 6 and 7 always pass."
    for pc,(name,n) in sorted(roots.items()):
        yield "\nvoid "+name+"() {"
        yield from block(pc,pc+n,"    ")
        yield "}"


if __name__=="__main__":
    out = Path("build/decompiled")
    out.mkdir(exist_ok=True)
    (out/"model.pseudo").write_text("\n".join(recover())+"\n")
    lines = Path("switch/tev.txt").read_text().splitlines()
    patterns = [tuple(int(x,16) for x in line.split()) for line in lines if line.strip()]
    with (out/"materials.pseudo").open("w") as f:
        print("// Reconstructed from the observed PICA combiner signatures in switch/tev.txt.",file=f)
        print("// Inputs are 8-bit components. Initially prev = 0 and buf = nextBuf = the initial combiner color.",file=f)
        print("// t0, t1, t2 are texture samples. The result is prev before alpha testing, fog and framebuffer blending.",file=f)
        for i,p in enumerate(patterns,1):
            print(f"// program {i}, compact {i+len(patterns)}",file=f)
            print(re.sub(r"unpack8\(wordAt\(d\+(\d+)u\)\)",lambda m:f"constant[{(int(m[1])-28)//5}]",
                         program(p)),file=f)
            print(file=f)

