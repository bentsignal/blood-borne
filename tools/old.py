# old.py OBJECTS FILE...: which of these C and C++ files (from the top folder) must be compiled again: those whose object in the
# folder OBJECTS is missing, or older than the file or than anything of ours it includes, however deep. The original's
# headers in old/gpu never change, so they are not followed.
import os, re, sys

FOLDERS = ["old/src", "gpu_tests/glue", "gpu_tests/ref", "shader/ref", "net_tests/ref", "out", "guest"]
known = {}


def included(file):
    if file not in known:
        known[file] = set()
        text = open(file, encoding="utf-8", errors="replace").read()
        for name in re.findall(r'^[ \t]*#[ \t]*include[ \t]*"([^"]+)"', text, re.M):
            for folder in [os.path.dirname(file)] + FOLDERS:
                path = os.path.normpath(os.path.join(folder, name)).replace("\\", "/")
                if os.path.isfile(path):
                    if not path.startswith("old/gpu/"): known[file].add(path)
                    break
    return known[file]


for file in sys.argv[2:]:
    all, new = set(), [os.path.normpath(file).replace("\\", "/")]
    while new:
        f = new.pop()
        if f not in all: all.add(f); new += included(f)
    made = sys.argv[1] + "/" + file.replace("/", "_").replace(".", "_") + ".o"
    if not os.path.exists(made) or os.path.getmtime(made) <= max(map(os.path.getmtime, all)): sys.stdout.write(file + "\n")
