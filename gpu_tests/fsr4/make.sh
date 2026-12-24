#!/usr/bin/env bash
# Builds out/fsr4: the tests' program beside stand-ins for AMD's DLLs of FSR 4.1 (provider.cpp) and made-up recordings of
# 4.1.1 (pass.comp). Nothing of AMD's is in it. It is a folder of its own so that no game ever finds them.
# Runs in the MSYS2 CLANG64 shell of quick.sh; GLSLC: glslc of the Vulkan SDK, or another.
set -euo pipefail
cd "$(dirname "$0")/../.."
out=out/fsr4; sdk=old/gpu/fsr24/sdk
mkdir -p $out/fsr24 $out/broken $out/noapi
flags=(-std=c++20 -O2 -shared -w -I$sdk/api/include -I$sdk/upscalers/include -static-libgcc -DWIN32_LEAN_AND_MEAN -DNOMINMAX)
clang++ "${flags[@]}" '-DVERSION="4.1.1"' gpu_tests/fsr4/provider.cpp -o $out/amd_fidelityfx_upscaler_dx12.dll -ld3d12 -ldxguid
clang++ "${flags[@]}" '-DVERSION="4.1.2"' gpu_tests/fsr4/provider.cpp -o $out/fsr24/amd_fidelityfx_upscaler_dx12.dll -ld3d12 -ldxguid
clang++ "${flags[@]}" '-DVERSION="4.1.2"' -DVULKAN gpu_tests/fsr4/provider.cpp -o $out/fsr24/amd_fidelityfx_upscaler_vk.dll
# What is to be refused: files that are no DLLs, and DLLs without the API.
for api in dx12 vk; do
    echo "no DLL" > $out/broken/amd_fidelityfx_upscaler_$api.dll
    echo 'extern "C" __declspec(dllexport) int nothing() { return 0; }' | clang++ -shared -static-libgcc -x c++ - -o $out/noapi/amd_fidelityfx_upscaler_$api.dll
done
python - "$out" "${GLSLC:-glslc}" <<'PY'
import os, shutil, subprocess, sys
out, glslc = sys.argv[1], sys.argv[2]
names = ["spd", "prepass", "pass0_post"] + [f"pass{k}{s}" for k in range(1, 13) for s in ("", "_post")] + ["postpass", "rcas"]
kind = lambda n: 0 if n == "spd" else 1 if n == "prepass" else 4 if n == "postpass" else 5 if n == "rcas" else 3 if n.endswith("_post") else 2
code = {}
for k in range(6):
    to = f"{out}/kind{k}.spv"
    subprocess.run([glslc, "--target-env=vulkan1.3", f"-DKIND={k}", "gpu_tests/fsr4/pass.comp", "-o", to], check=True)
    code[k] = open(to, "rb").read()
    os.remove(to)
for number, name in enumerate(["t1080_m0", "t1080_m1", "t2160_m0", "t2160_m1"]):
    folder = f"{out}/fsr4_411/{name}"
    os.makedirs(folder, exist_ok=True)
    for n in names: open(f"{folder}/{n}.spv", "wb").write(code[kind(n)])
    open(f"{folder}/initializer.bin", "wb").write(b"".join(((i * 2654435761 + number) & 0xffffffff).to_bytes(4, "little") for i in range(32768)))
open(f"{out}/fsr4_411/version.txt", "wb").write(b"a made-up DLL \r\nmore\n")
# Recordings with something wrong.
def wrong(name, file, change):
    shutil.rmtree(f"{out}/{name}", ignore_errors=True)
    shutil.copytree(f"{out}/fsr4_411/t1080_m0", f"{out}/{name}/t1080_m0")
    with open(f"{out}/{name}/t1080_m0/{file}", "rb") as f: data = f.read()
    with open(f"{out}/{name}/t1080_m0/{file}", "wb") as f: f.write(change(data))
wrong("unknown", "postpass.spv", lambda d: d.replace(b"r_reprojected_color", b"r_reprojected_colxx"))
wrong("cut", "initializer.bin", lambda d: d[:-4])
wrong("no_spirv", "pass7.spv", lambda d: b"none" + d[4:])
wrong("malformed", "pass7.spv", lambda d: d[:20] + bytes(4) + d[24:])
wrong("missing", "rcas.spv", lambda d: d)
os.remove(f"{out}/missing/t1080_m0/rcas.spv")
PY
cp -u out/bin/gpu-tests.exe $out/
echo "Built $out"
