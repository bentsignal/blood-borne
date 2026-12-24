#!/usr/bin/env bash
# The piece frame_gen with DLLs that are made up here (fakes/): NVIDIA's DLSS and AMD's ML-FG, which are not to be had
# without their makers' licence or GPU. They lie in a folder of their own, out/frame_gen, with a copy of gpu-tests.exe:
# beside the game's programs, the game would load them. Runs in an MSYS2 CLANG64 shell, after `host/quick.sh gpuref` and
# `blood build gpu_tests.main -o out/bin/gpu-tests.exe`:
#
#     gpu_tests/frame_gen.sh [name...]      only those runs; their output is in out/frame_gen/NAME.txt
set -uo pipefail
cd "$(dirname "$0")/.."
out=$PWD/out/frame_gen; sdk=old/gpu/fsr24/sdk; dll=amd_fidelityfx_framegeneration_dx12.dll
rm -rf "$out"; mkdir -p "$out"/{none,bare,dlss,ml/fsr24,ml/bad}
flags=(-std=c++20 -O1 -shared -static-libgcc -D_WINDOWS -DNOMINMAX -DVK_USE_PLATFORM_WIN32_KHR -Wno-deprecated-declarations)
clang++ "${flags[@]}" gpu_tests/fakes/dlss.cpp -o "$out/dlss/bbport_dlss.dll" || exit 1
clang++ "${flags[@]}" -I$sdk/api/include -I$sdk/framegeneration/include gpu_tests/fakes/ffx_framegeneration.cpp -o "$out/ml/$dll" -ld3d12 -ldxguid || exit 1
cp "$out/ml/$dll" "$out/ml/fsr24/$dll"
echo "not NVIDIA's" > "$out/dlss/nvngx_dlss.dll"
echo "not a DLL" > "$out/ml/bad/$dll"
cp "$out/dlss/bbport_dlss.dll" "$out/bare/" # without NVIDIA's own
for d in none bare dlss ml; do cp out/bin/gpu-tests.exe "$out/$d/"; done

export PATH="$PWD/out/bin:$PATH"
failed=0 piece=frame_gen wanted=" $* "
# run NAME FOLDER [variable=value...]
run() {
    local name=$1 folder=$2 result; shift 2
    [[ $wanted == "  " || $wanted == *" $name "* ]] || return 0
    (cd "$out/$folder" && env "$@" ./gpu-tests.exe "$(cygpath -m "$OLDPWD")/out/ref/bbgpuref.dll" $piece) > "$out/$name.txt" 2> "$out/$name.err"
    result=$?
    # Both sides end DLSS once when the program ends, if it was ready.
    echo "$name: $(grep -E "^(ok  |FAIL) $piece" "$out/$name.txt" || echo "no end, exit code $result"); shutdowns $(grep -c 'fake DLSS: shutdown' "$out/$name.txt")"
    ((result == 0)) || { failed=1; grep -vE '^ VK_|^probe' "$out/$name.txt" | tail -n 40; }
}
start=(BB_TEST_CASE=none)
run none none BB_TEST_CASE=
run no-nvidia bare "${start[@]}"
run dlss dlss BB_TEST_CASE=
run dlss-off dlss "${start[@]}" BB_DLSS=0
run dlss-disabled dlss "${start[@]}" BB_TEST_DISABLE=1
for what in configure instance instance-missing device device-missing initialize no-frames negative two old new zero null; do run "dlss-$what" dlss BB_TEST_CASE=13,17,19 FAKE_DLSS=$what; done
run ml ml BB_TEST_ML=1
# Blood's upscaler with Blood's DLSS.
piece=upscaler
run upscaler dlss BB_TEST_CASE=
exit $failed
