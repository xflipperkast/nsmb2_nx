"""Use libnx SD paths and query file sizes on the already-open stream."""
from pathlib import Path
import sys

source, dest = map(Path, sys.argv[1:])
code = source.read_text().replace("#include <SDL3/SDL.h>", "")
code = code.replace("SDL_GetBasePath()", '"sdmc:/switch/nsmb2_nx"')
old = "return exefs ? exefs->size() : fs::file_size(host_path);"
if code.count(old) != 1:
    raise ValueError("Unexpected Clockwork File::size implementation")
dest.write_text(code.replace(old, """if (exefs) return exefs->size();
        host.clear();
        host.seekg(0, std::ios::end);
        auto end = host.tellg();
        if (end < 0) fatal("Cannot query size of %s", host_path.string().c_str());
        return uint64_t(end);"""))
