#!/bin/bash
# construye portero.exe (ARM64 y x64 para probar en el PC), sin CRT, con clang/lld
set -e
cat > k.def <<'D'
LIBRARY kernel32.dll
EXPORTS
CloseHandle
CreateFileW
CreateMutexW
CreateProcessW
ExitProcess
GetCommandLineW
GetCurrentProcess
GetCurrentProcessId
GetLastError
GetModuleFileNameW
GetModuleHandleW
GetProcAddress
GetUserDefaultUILanguage
GetWindowsDirectoryW
LoadLibraryExW
OpenProcess
QueryFullProcessImageNameW
ReadFile
SetPriorityClass
SetProcessWorkingSetSize
Sleep
VirtualAlloc
VirtualFree
lstrlenW
D
printf 'LIBRARY advapi32.dll\nEXPORTS\nRegCloseKey\nRegCreateKeyExW\nRegGetValueW\nRegSetValueExW\n' > a.def
for m in "arm64 aarch64 -mno-outline-atomics arm64" "i386:x86-64 x86_64 -mno-stack-arg-probe x64"; do set -- $m
 for d in k a; do llvm-dlltool -m $1 -d $d.def -l $d$4.lib; done
 clang --target=$2-w64-windows-gnu -ffreestanding -fno-stack-protector -fasynchronous-unwind-tables $3 -Os -c -w -D_WIN32_WINNT=0x0A00 -I/usr/share/mingw-w64/include -I. portero.c -o p$4.obj
 lld-link /machine:$4 /subsystem:windows,6.0 /entry:Entrada /nodefaultlib /out:portero_$4.exe p$4.obj k$4.lib a$4.lib
done; ls -la portero_*.exe
