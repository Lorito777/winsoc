#!/usr/bin/env python3
"""Posicion que no va de primera (float2 uv; float4 pos): bi_emit_lea_attr() solo tomaba el atajo de la posicion
si nir_src_is_zero(src[0]). En la variante de posicion lo unico que se escribe sin tabla es la posicion, sea cual sea su numero.
Uso: parche_pos.py ORIGEN DESTINO. Solo para las DLL de la 1.1; comprueba cada byte."""
import pefile, struct, sys
o, d = sys.argv[1:3]
S = {'arm64': (0x1804fe470, '20070036', struct.pack('<I', 0x14000000 | (0x1804fe4a4 - 0x1804fe470) >> 2)),
     'x64': (0x18056cf94, '0f843a010000', b'\xe9' + struct.pack('<i', 0x18056cfd9 - (0x18056cf94 + 5)) + b'\x90'),
     'x86': (0x10512850, '0f840f010000', b'\xe9' + struct.pack('<i', 0x10512879 - (0x10512850 + 5)) + b'\x90')}
for n, (va, v, w) in S.items():
    f = f'{o}/maliumd_{n}.dll'; p = pefile.PE(f, fast_load=True); b = bytearray(open(f, 'rb').read()); v = bytes.fromhex(v)
    k = p.get_offset_from_rva(va - p.OPTIONAL_HEADER.ImageBase); assert b[k:k+len(v)] == v and len(v) == len(w), n
    b[k:k+len(v)] = w; open(f'{d}/maliumd_{n}.dll', 'wb').write(b); print('bien', n, hex(k))
