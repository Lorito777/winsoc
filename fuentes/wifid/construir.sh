#!/bin/bash
# construye wifid.exe y redes.exe (ARM64, sin CRT) con clang/lld
set -e
CC="clang --target=aarch64-w64-windows-gnu -ffreestanding -fno-stack-protector -mno-outline-atomics -O2 -c -w -D_WIN32_WINNT=0x0A00 -I/usr/share/mingw-w64/include -I."
for d in *.def; do llvm-dlltool -m arm64 -d $d -l ${d%.def}.lib; done
for f in $FUENTES; do $CC $f -o ${f%.c}.obj; done
lld-link /machine:arm64 /subsystem:$SUB /entry:$ENT /nodefaultlib /out:$OUT $(for f in $FUENTES; do echo ${f%.c}.obj; done) *.lib
