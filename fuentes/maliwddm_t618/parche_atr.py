#!/usr/bin/env python3
"""Datos de vertice con huecos (el sombreador usa v0, v1 y v3): pan_shader_update_info() contaba los bits de inputs_read y
panfrost_emit_vertex_buffers() solo escribia esos primeros descriptores; el ultimo quedaba en basura. Debe ser el ultimo
bit usado: util_last_bit(inputs_read >> VERT_ATTRIB_GENERIC0). Uso: parche_atr.py ORIGEN DESTINO (sobre las de parche_pos.py)."""
import pefile, struct, sys
o, d = sys.argv[1:3]
h = bytes.fromhex
S = {'arm64': (0x1801c8138, h('2001679e09f000b90058200e00b8310e0104040e017400fd'),
        h('09f000b9') + struct.pack('<5I', 0x530F7D29, 0x5AC01129, 0x5280040A, 0x4B090149, 0x29000000 | 58 << 15 | 9 << 10 | 9)),
     'x64': (0x1801e9870, h('4589c141d1e94181e1555555554529c84589c14181e13333333341c1e8024181e0333333334501c84589c141c1e9044501c14181e10f0f0f0f4569c10101010141c1e818'), h('41c1e80f478d440001450fbdc0')),
     'x86': (0x101cb9e0, h('89d7d1ef81e75555555529fa89d781e733333333c1ea0281e23333333301fa89d7c1ef0401d781e70f0f0f0f69d701010101c1ea18'), h('c1ea0f8d5412010fbdd2'))}
for n, (va, v, w) in S.items():
    if len(w) < len(v): w += b'\xeb' + bytes([len(v) - len(w) - 2]) + b'\x90' * (len(v) - len(w) - 2)
    f = f'{o}/maliumd_{n}.dll'; p = pefile.PE(f, fast_load=True); b = bytearray(open(f, 'rb').read())
    k = p.get_offset_from_rva(va - p.OPTIONAL_HEADER.ImageBase); assert b[k:k+len(v)] == v and len(v) == len(w), n
    b[k:k+len(v)] = w; open(f'{d}/maliumd_{n}.dll', 'wb').write(b); print('bien', n, hex(k), len(v))
