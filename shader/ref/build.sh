#!/usr/bin/env bash
# The C++ side of the shader tests: out/bin/bb-shader-ref.exe, the C++ recompiler on golden files (replay.cpp).
# Compiles only what differs from the graphics library that host/build.sh built, here or in $BB_BUILT (another
# checkout), in an MSYS2 CLANG64 shell.
set -euo pipefail
cd "$(dirname "$0")/../.."
built=${BB_BUILT:-$PWD}; tree=$(cd "$built" && pwd -W); here=$(pwd -W); obj=out/shader-ref; mkdir -p "$obj" out/bin
built=$(cd "$built" && pwd -W)
rule=$(awk '/^build .*shader_recompiler\/recompiler.cpp.obj:/{on=1} on && / DEFINES = | FLAGS = | INCLUDES = /{sub(/^[^=]*= /,""); print} on && /^$/{exit}' "$built/out/host/build.ninja")
# This checkout's own sources; the submodules and generated headers of the built one.
flags=$(echo "$rule" | tr '\n' ' ' | sed 's/\\"/\x22/g; s/"\([^"]*\)"/\1/g' | sed "s#$tree/old/gpu/shim#$here/old/gpu/shim#g; s#$tree/old/gpu/shadps4#$here/old/gpu/shadps4#g; s#$tree/old/gpu/mingw#$here/old/gpu/mingw#g" | sed 's/-DBB_FONT_PATH=[^ ]*//')
compile() { # source, object, more flags
    if [[ ! $2 -nt $1 || -n $(find old/gpu/shadps4/shader_recompiler shader/ref -newer "$2" \( -name '*.h' -o -name '*.inc' \) | head -1) ]]; then
        clang++ $flags -I$obj -Ishader/ref ${3:-} -c "$1" -o "$2"
    fi
}
python tools/cut.py old $obj shader/ref/replay_recompiler.cpp
passes=old/gpu/shadps4/shader_recompiler/ir/passes
compile shader/ref/replay.cpp $obj/replay.o & compile shader/ref/replay_recompiler.cpp $obj/recompiler.o &
compile old/tests/test_gpu_runtime_stubs.cpp $obj/stubs.o &
clang -std=gnu11 -O2 -Iold/src -c old/src/compat_win.c -o $obj/compat.o &
# The recorded user data in place of the walker's (its tables are not recorded).
compile $passes/flatten_extended_userdata_pass.cpp $obj/flatten.o "-include shader/ref/replay_flat.h" &
# The same order of work in every run; the game's depends on addresses.
compile $passes/phi_simplification_pass.cpp $obj/phi.o "-include shader/ref/replay_phi.h" &
wait
libs=$(awk '/^build gpu\/srt-walker-test.exe:/{on=1} on && / LINK_LIBRARIES = /{sub(/^[^=]*= /,""); print; exit}' "$built/out/host/build.ninja" |
    sed -E "s#\\$:#:#g; s#(^| )((gpu|CMakeFiles)/)#\1$built/out/host/\2#g")
clang++ -O2 -g -o out/bin/bb-shader-ref.exe $obj/replay.o $obj/recompiler.o $obj/stubs.o $obj/compat.o $obj/flatten.o $obj/phi.o $libs
echo "Built out/bin/bb-shader-ref.exe"
