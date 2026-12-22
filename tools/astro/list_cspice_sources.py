"""Lists the CSPICE sources plato::astro needs, a quarter of them: the rest would take
minutes to build.

    python tools/astro/list_cspice_sources.py build/downloads/cspice-N0067-full/src/cspice

Writes cmake/cspice_sources.txt. Run it, on a whole unpacked CSPICE, after calling a function
of CSPICE's that is new to the engine: add it to ROOTS (a missing one is a link error).
"""

import re
import sys
from pathlib import Path

# What engine/astro and tests/astro call.
ROOTS = """erract_c errprt_c failed_c getmsg_c reset_c bodn2c_c ldpool_c clpool_c spklef_c
spkuef_c spkgeo_c tisbod_c xf2rav_c bodvcd_c str2et_c""".split()

COMMENT = re.compile(r"/\*.*?\*/", re.S)
# At the start of a line, but for the space a "/* Subroutine */" leaves; an "extern" list of
# what a function calls is indented further.
DEFINITION = re.compile(r"^ ?(?:int|doublereal|integer|logical|real|void|char|double|VOID|shortint)"
                        r"[ \t*]+(\w+)\s*\(|^(\w+)\s*\("
                        r"|^ftnlen (\w+)\[\]", re.M)  # and f2c's one table


def main() -> None:
    folder = Path(sys.argv[1])
    words, home = {}, {}
    for file in sorted(folder.glob("*.c")):
        text = COMMENT.sub("", file.read_text(encoding="latin1"))
        words[file.name] = set(re.findall(r"[A-Za-z_]\w*", text))
        for names in DEFINITION.findall(text):
            home.setdefault("".join(names), file.name)
    needed, seen, todo = set(), set(), list(ROOTS)
    while todo:
        name = todo.pop()
        if name in seen:
            continue
        seen.add(name)
        own = [file for file in (f"{name}.c", f"{name.rstrip('_')}.c") if file in words]
        file = own[0] if own else home.get(name)
        if file and file not in needed:
            needed.add(file)
            todo += [word for word in words[file]
                     if word in home or f"{word.rstrip('_')}.c" in words]
    out = Path(__file__).resolve().parents[2] / "cmake/cspice_sources.txt"
    out.write_text("\n".join(sorted(needed)) + "\n", encoding="utf-8", newline="\n")
    print(f"{len(needed)} of {len(words)} files: {out}")


if __name__ == "__main__":
    main()
