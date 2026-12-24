#!/bin/bash
# correr.sh N SEMILLA   (desde la carpeta de wifid)
C="gcc -g -O1 -w -fsanitize=address,undefined -fno-sanitize=alignment -fno-sanitize-recover=all -fno-builtin -fno-tree-loop-distribute-patterns -fshort-wchar -Ifuzz/inc -I."
$C -c wcrypto.c -o /tmp/fc.o && $C -c wpa.c -o /tmp/fw.o && $C fuzz/fuzz.c /tmp/fc.o /tmp/fw.o -o /tmp/fuzz || exit 1
ASAN_OPTIONS=detect_leaks=0 timeout ${T:-100} /tmp/fuzz $1 $2 2>&1 | head -${L:-30}
