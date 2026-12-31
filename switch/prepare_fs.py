"""Use libnx SD paths and query file sizes on the already-open stream."""
from pathlib import Path
import sys

source, dest = map(Path, sys.argv[1:])
code = source.read_text().replace("#include <SDL3/SDL.h>", "")
code = code.replace("SDL_GetBasePath()", '"sdmc:/switch/nsmb2_nx"')
# Suppress guest writes while the native custom course owns the scene.
code = 'extern "C" int course_session();\n' + code.replace(
    "host.write(reinterpret_cast<const char *>(mem::ptr(src)), len);",
    "if (!course_session()) host.write(reinterpret_cast<const char *>(mem::ptr(src)), len);"
).replace("fs::resize_file(host_path, n);", "if (!course_session()) fs::resize_file(host_path, n);")
old = "return exefs ? exefs->size() : fs::file_size(host_path);"
if code.count(old) != 1:
    raise ValueError("Unexpected Clockwork File::size implementation")
dest.write_text(code.replace(old, """if (exefs) return exefs->size();
        host.clear();
        host.seekg(0, std::ios::end);
        auto end = host.tellg();
        if (end < 0) fatal("Cannot query size of %s", host_path.string().c_str());
        return uint64_t(end);"""))
