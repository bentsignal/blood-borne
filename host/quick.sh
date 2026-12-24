#!/usr/bin/env bash
# Builds one of these DLLs in seconds, with the libraries that host/build.sh has built, in this checkout or in $BB_BUILT
# (another checkout). Runs in an MSYS2 CLANG64 shell.
#
#   quick.sh           out/bin/bbhost.dll: the libraries that Blood calls (bbhost.def)
#
# The others are the original for the tests, and need `build.sh refs`:
#
#   quick.sh ref       out/ref/bbref.dll: the unchanged runtime, for tests/
#   quick.sh gpuref    out/ref/bbgpuref.dll: the unchanged graphics, for gpu_tests/
#   quick.sh netref    out/ref/bbnetref.dll: the unchanged online side, for net_tests/
#   quick.sh glue      out/ref/bbglue.dll: the graphics' classes with their functions in Blood (gpu_tests/glue), for the
#                      pieces that drive both sides with the same C++: image, motion, runtime, rasterizer
set -euo pipefail
cd "$(dirname "$0")/.."
built=$(cygpath -m "${BB_BUILT:-$PWD}"); tree=$built; what=${1:-}; obj=out/quick; [[ -z $what ]] || obj=out/quick-ref
mkdir -p "$obj" out/bin out/ref guest/lib
ours=() doors=()
case $what in
    '') ours=(host/libs/*) ;;
    ref) ;;
    gpuref) doors=(gpu_tests/ref/*.cpp) ;;
    netref) doors=(net_tests/ref/*.cpp) ;;
    glue) ours=(gpu_tests/glue/*.c old/src/compat_win.c); doors=(gpu_tests/glue/*.cpp gpu_tests/ref/{image,motion,runtime,rasterizer}.cpp) ;;
    *) echo "No '$what': ref, gpuref, netref, glue or nothing" >&2; exit 1 ;;
esac
case $what in ref|gpuref|netref)
    ours=(gpu_tests/glue/ports.c old/src/compat_win.c old/src/runtime*.c old/src/{local_chalice,lc_desc,lc_platform,offline_slot}.cpp) ;;
esac
flags=(-O2 -g -DNDEBUG -DMINIZ_STATIC_DEFINE -DNOMINMAX -DVK_USE_PLATFORM_WIN32_KHR -DWIN32_LEAN_AND_MEAN -DIMGUI_IMPL_VULKAN_NO_PROTOTYPES
    "-DBB_FONT_PATH=\"$tree/third_party/fonts/DejaVuSans.ttf\"" -I/clang64/include/vma -I"$tree/third_party/imgui" -I"$tree/third_party/imgui/backends"
    -Iold -Iold/src -I"$tree/old" -I"$tree/old/gpu/third_party/magic_enum/include" -I"$tree/old/gpu/third_party/magic_enum/include/magic_enum"
    -I"$tree/old/gpu/third_party/miniz" -I"$built/out/host/gpu/third_party/miniz"
    -I"$tree/old/gpu/third_party/sirit/include" -I"$tree/old/gpu/third_party/sirit/externals/SPIRV-Headers/include")
# gpu_flags FILE OUT: writes the compiler flags for C++ that uses the original's classes: those that the full build used
# for the file that it names with "// FLAGS OF", or the library's common ones.
gpu_flags() {
    local of library=bbgpu common=video_core/amdgpu/tiling.cpp
    [[ $1 != net_tests/* ]] || { library=bbnet; common=shadnet/server_probe.cpp; }
    of=$(sed -nE 's#^// FLAGS OF ([^ ]+)$#\1#p' "$1" | tr -d '\r')
    awk -v of="/${of:-$common}.obj:" -v library="$library" 'index($0, "build gpu/CMakeFiles/" library ".dir/") == 1 && index($0, of){on=1}
        on && /^  (DEFINES|FLAGS|INCLUDES) =/{sub(/^  [A-Z]+ = */,""); print} on && /^$/{exit}' "$built/out/host/build.ninja" |
        sed -E 's/\$:/:/g; s#\\([^"])#/\1#g' | tr '\n' ' ' > "$2"
}
objects=(); jobs=(); old="|$(python tools/old.py "$obj" "${ours[@]}" "${doors[@]}" | tr -d '\r' | tr '\n' '|')"
for f in "${ours[@]}" "${doors[@]}"; do
    o=$obj/$(echo "$f" | tr '/.' '__').o; objects+=("$o")
    [[ $old == *"|$f|"* ]] || continue
    while (($(jobs -rp | wc -l) >= 6)); do sleep .1; done
    if [[ $f == *_tests/*.cpp ]]; then
        gpu_flags "$f" "$o.flags"
        clang++ "@$o.flags" -w -Igpu_tests/glue -Igpu_tests/ref -Ishader/ref -Iout -c "$f" -o "$o" &
    elif [[ $f == *.cpp ]]; then clang++ -std=c++23 "${flags[@]}" -c "$f" -o "$o" &
    else clang -std=gnu11 "${flags[@]}" -c "$f" -o "$o" &
    fi
    jobs+=($!)
done
for j in "${jobs[@]:-}"; do [[ -z $j ]] || wait "$j"; done
# The libraries of the full build's link (host/build.sh writes them down).
libs=$built/out/host/libs.txt
[[ -z $what || ! -f $built/out/host/libs-refs.txt ]] || libs=$built/out/host/libs-refs.txt
[[ -z $what ]] || grep -q libbbnet.a "$libs" || { echo "Build the references' libraries first: bash host/build.sh refs, in $built" >&2; exit 1; }
libs=$(sed -E "s#^([^-/:]+(/[^:]*)?\.(a|obj))\$#$built/out/host/\1#" "$libs" | tr -d '\r')
if [[ $what == ref ]]; then
    # What the tests call: all that the headers of the runtime declare.
    { printf 'LIBRARY bbref.dll\nEXPORTS\n'; printf '    %s\n' bbgpu_register_kernel bbgpu_resolve lc_install lc_prepare lc_set_host runtime_thread_tcb_offset
        grep -ohE '\bruntime_[a-z0-9_]+ ?\(' old/src/runtime.h old/gpu/shim/bbgpu.cpp | tr -d ' (' | sort -u | sed 's/^/    /'; } > "$obj/bbref.def"
    objects+=("$obj/bbref.def")
fi
if [[ -n $what ]]; then
    dll=out/ref/bb$what.dll
    clang++ -O2 -g -shared -mwindows -o "$dll" "${objects[@]}" $libs
    echo "Built $dll"; exit
fi
clang++ -O2 -g -shared -mwindows host/bbhost.def -o "$obj/bbhost.dll" "${objects[@]}" $libs
llvm-strip --strip-debug -o out/bin/bbhost.dll "$obj/bbhost.dll"
. host/import_libs.sh
# The other DLLs, from the checkout that has them.
[[ $built == "$(cygpath -m "$PWD")" ]] || for f in "$built"/out/bin/*.dll; do n=out/bin/$(basename "$f"); [[ -e $n ]] || ln "$f" "$n"; done
mkdir -p out/bin/LocalChalice; cp data/local_chalice/catalog.bin out/bin/LocalChalice/
# The original's pad by itself, for tests/pad.blood.
if [[ ! out/bin/padref.dll -nt tests/pad_ref.c ]]; then
    clang -std=gnu11 -O2 -w -pthread -DWIN32_LEAN_AND_MEAN -Iold -Iold/src -shared tests/pad_ref.c -o out/bin/padref.dll guest/lib/SDL3.lib
fi
echo "Built out/bin/bbhost.dll"
