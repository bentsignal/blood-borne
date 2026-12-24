#!/usr/bin/env bash
# Builds shader-test and runs it on the golden shaders (SHADER.md): test.sh [--stage NAME] [--chain] [--only TEXT]
# [--diff] [--time N]. In Git Bash; about 10 seconds.
set -euo pipefail
export PATH="/s/dev/tools/blood-llvm/bin:/s/dev/tools/blood-0.0.19/bin:$PATH"
cd "$(dirname "$0")/.."
mkdir -p out/bin
blood load . > out/load.txt 2>&1 || { head -60 out/load.txt; exit 1; }
blood check --all-errors 2>&1 | tail -60
blood build shader_tests.main -o out/bin/shader-test.exe --release 2>&1 | grep -v '^ok' || true
./out/bin/shader-test.exe "${GOLDEN:-S:/dev/blood-borne/.local/golden}" "$@"
