#!/bin/bash
# build.sh <src.c> <out.sys> [extra cflags]
set -e
W=/root/wdk
SRC=$1; OUT=$2; shift 2
clang --target=aarch64-pc-windows-msvc -fms-extensions -fms-compatibility -fms-compatibility-version=19.40 \
  -ffreestanding -fno-stack-protector -mno-outline-atomics -O2 -c -w \
  -D_ARM64_ -DARM64 -D_WIN64 -D_KERNEL_MODE -DWINNT=1 -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A00000C -DWINVER=0x0A00 \
  -DKMDF_VERSION_MAJOR=1 -DKMDF_VERSION_MINOR=15 -DPOOL_NX_OPTIN=1 -DPOOL_ZERO_DOWN_LEVEL_SUPPORT \
  -I$W/Include/wdf/kmdf/1.15 -I$W/Include/10.0.28000.0/km -I$W/Include/10.0.28000.0/km/crt -I$W/Include/10.0.28000.0/shared \
  "$@" -o ${OUT%.sys}.obj $SRC
clang --target=aarch64-pc-windows-gnu -ffreestanding -fno-builtin -O2 -c -o /root/drvbuild/shim.obj /root/drvbuild/shim.c
lld-link /DRIVER /SUBSYSTEM:NATIVE,10.0 /TSAWARE:NO /VERSION:10.0 /OSVERSION:10.0 /STACK:0x40000 /MERGE:.impcall=.rdata /ENTRY:FxDriverEntry /NODEFAULTLIB /MACHINE:ARM64 /OUT:$OUT ${OUT%.sys}.obj /root/drvbuild/shim.obj \
  $W/Lib/wdf/kmdf/arm64/1.15/wdfdriverentry.lib $W/Lib/wdf/kmdf/arm64/1.15/wdfldr.lib \
  $W/Lib/10.0.28000.0/km/arm64/ntoskrnl.lib $W/Lib/10.0.28000.0/km/arm64/hal.lib \
  $W/Lib/10.0.28000.0/km/arm64/bufferoverflowfastfailk.lib
