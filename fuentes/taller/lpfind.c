/* lpfind: busca una particion logica (vendor, system...) dentro de "super" (formato LP de Android) y escribe
 * "desplazamiento_bytes tamano_bytes" si es de un solo trozo. Solo lee. Proyecto WINSOC.
 * Uso: lpfind /dev/mmcblk0pN vendor */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#pragma pack(push, 1)
struct geo { uint32_t magic, struct_size; uint8_t checksum[32]; uint32_t metadata_max_size, metadata_slot_count, logical_block_size; };
struct desc { uint32_t offset, num_entries, entry_size; };
struct hdr { uint32_t magic; uint16_t major, minor; uint32_t header_size; uint8_t header_checksum[32]; uint32_t tables_size; uint8_t tables_checksum[32];
             struct desc partitions, extents, groups, block_devices; };
struct part { char name[36]; uint32_t attributes, first_extent_index, num_extents, group_index; };
struct ext { uint64_t num_sectors; uint32_t target_type; uint64_t target_data; uint32_t target_source; };
#pragma pack(pop)
int main(int n, char **v)
{
    static uint8_t b[65536];
    int f, i; struct geo g; struct hdr h;
    if (n < 3 || (f = open(v[1], O_RDONLY)) < 0) return 1;
    if (pread(f, &g, sizeof g, 4096) != sizeof g || g.magic != 0x616c4467) { fprintf(stderr, "sin geometria LP\n"); return 2; }
    /* primera ranura de metadatos: despues de 4096 reservados + 2 copias de geometria */
    if (pread(f, &h, sizeof h, 4096 + 2 * 4096) != sizeof h || h.magic != 0x414c5030) { fprintf(stderr, "sin metadatos LP\n"); return 3; }
    if (h.tables_size > sizeof b || pread(f, b, h.tables_size, 4096 + 2 * 4096 + h.header_size) != (ssize_t)h.tables_size) return 4;
    for (i = 0; i < (int)h.partitions.num_entries; i++) {
        struct part *p = (struct part *)(b + h.partitions.offset + i * h.partitions.entry_size);
        if (strncmp(p->name, v[2], 36)) continue;
        if (p->num_extents != 1) { fprintf(stderr, "%s tiene %u trozos\n", v[2], p->num_extents); return 5; }
        struct ext *e = (struct ext *)(b + h.extents.offset + p->first_extent_index * h.extents.entry_size);
        if (e->target_type != 0) return 6;
        printf("%llu %llu\n", (unsigned long long)e->target_data * 512, (unsigned long long)e->num_sectors * 512);
        return 0;
    }
    fprintf(stderr, "no encontre %s\n", v[2]);
    return 7;
}
