#!/usr/bin/env bash
# Builds out/bin/bbhost.dll, the libraries that Blood calls, and the import libraries for the Blood linker. Runs in an
# MSYS2 CLANG64 shell with the packages packaging/windows needs. `build.sh refs` also builds the original's graphics and
# online side, which only the tests' references need (quick.sh ref, gpuref, netref, glue). $BB_JOBS: how many compilers at
# once.
set -euo pipefail
cd "$(dirname "$0")/.."
fsr="$PWD/third_party/fsr-vulkan"
for patch in "$PWD"/third_party/fsr-vulkan-patches/*.patch; do
    git -C "$fsr" apply --reverse --check "$patch" 2>/dev/null || git -C "$fsr" apply "$patch"
done
mkdir -p out/bin guest/lib
refs=$([[ ${1:-} == refs ]] && echo ON || echo OFF)
cmake -S host -B out/host -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBB_REFS=$refs -DBB_PGO=off -DBB_LTO=OFF \
    -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ > out/cmake.log 2>&1 || { tail -30 out/cmake.log; exit 1; }
compile() { ninja -C out/host ${BB_JOBS:+-j "$BB_JOBS"} "$@" > out/host-build.log 2>&1 || { grep -v '^\[' out/host-build.log | tail -40; exit 1; }; }
# What host/quick.sh links with.
libs() { awk -v dll="$1" 'index($0, "build " dll){on=1} on && /LINK_LIBRARIES =/{sub(/.*LINK_LIBRARIES = */,""); print; exit}' out/host/build.ninja | tr ' ' '\n' | sed 's/\$:/:/g' | grep -v '^$'; }
compile bbhost; libs bbhost.dll > out/host/libs.txt
if [[ $refs == ON ]]; then compile bbgpu bbnet; libs librefs.dll > out/host/libs-refs.txt; fi
# The copy with debug information stays in out/host.
llvm-strip --strip-debug -o out/bin/bbhost.dll out/host/bbhost.dll
. host/import_libs.sh
# The DLLs of libraries that Blood calls itself, and what all these need of MSYS2, beside them, with `refs` also those of
# the references: tools/release.sh leaves them out. The Vulkan loader is the graphics driver's own.
for l in SDL3 avformat-* avcodec-* avutil-* swscale-* swresample-* libxxhash; do cp -u /clang64/bin/$l.dll out/bin/; done
todo=(out/bin/{bbhost,SDL3,avformat-*,avcodec-*,avutil-*,swscale-*,swresample-*,libxxhash}.dll); declare -A seen=([vulkan-1.dll]=1)
if [[ $refs == ON ]]; then
    for l in $(grep '\.dll\.a$' out/host/libs-refs.txt); do
        d=$(llvm-dlltool -I "$l"); [[ ! -f /clang64/bin/$d ]] || { cp -u "/clang64/bin/$d" out/bin/; todo+=("/clang64/bin/$d"); }
    done
fi
while ((${#todo[@]})); do
    f=${todo[0]}; todo=("${todo[@]:1}")
    for d in $(llvm-objdump -p "$f" | awk '/DLL Name:/{print $3}'); do
        [[ -n ${seen[$d]:-} || ! -f /clang64/bin/$d ]] && continue
        seen[$d]=1; cp -u "/clang64/bin/$d" out/bin/; todo+=("/clang64/bin/$d")
    done
done
echo "Built out/bin/bbhost.dll with $((${#seen[@]} - 1)) DLLs"
