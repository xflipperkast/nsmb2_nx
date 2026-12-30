"""Use the European build's English defaults without the desktop launcher."""
from pathlib import Path
import sys

source, dest = map(Path, sys.argv[1:])
code = source.read_text()
start = code.index("    static const ConsoleIdentity id = []")
end = code.index("    return id;", start)
code = code[:start] + """    static const ConsoleIdentity id{REGION_EUR, european_country(LANGUAGE_ENGLISH), LANGUAGE_ENGLISH};
""" + code[end:]
dest.write_text(code.replace('#include "frontend/games.h"', '').replace('#include "frontend/settings.h"', ''))
