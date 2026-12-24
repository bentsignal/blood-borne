#!/usr/bin/env bash
set -e
cd "$(dirname "$0")"; mkdir -p ../../out
LLD=${LLD:-$(ls ~/.rustup/toolchains/*/lib/rustlib/x86_64-pc-windows-msvc/bin/gcc-ld/ld.lld.exe | head -1)}
clang --target=x86_64-unknown-freebsd -O2 -mavx -ffreestanding -fPIC -fno-stack-protector -c guest.c -o ../../out/guest.o
"$LLD" -T flat.ld --oformat=binary ../../out/guest.o -o ../../out/guest.bin
