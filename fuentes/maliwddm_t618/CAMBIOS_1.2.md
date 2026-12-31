# GPU: qué cambia en la 1.2

Las `maliumd_*.dll` de la 1.2 son las de la 1.1 con dos correcciones puestas directamente en el binario (`parche_pos.py` y después `parche_atr.py`). En el código de Mesa equivalen a esto:

1. **Triángulos regados.** `src/panfrost/compiler/bifrost/bifrost_compile.c`, `bi_emit_lea_attr()`: el atajo de la posición exigía además `nir_src_is_zero(intr->src[0])`. Se quita esa condición, y el `assert` que la acompaña. Fallaba cuando el sombreador entrega otro dato antes de la posición, como hacen Unity y OBS.
2. **Texturas mal puestas.** `src/panfrost/compiler/pan_compiler.c`, `pan_shader_update_info()`: `attributes_read_count` contaba los datos usados con `util_bitcount64(inputs_read)`. Ahora es `util_last_bit64(inputs_read >> VERT_ATTRIB_GENERIC0)`. Fallaba cuando el sombreador se salta un dato.
