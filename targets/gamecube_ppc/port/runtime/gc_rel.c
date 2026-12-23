/* Resolve the fixed addresses used to translate REL modules to sections linked by the guest OS.
 * Nearest existing: targets/gamecube_ppc/tools/gcrel.py places and relocates the same sections for translation. */
#include "gc_rewind_internal.h"
#include <stdlib.h>
#include <string.h>

enum { MODULE_LIST_LIMIT = 256u };
static const u32 OS_MODULE_LIST = 0x800030c8u;

static int live_ram(u32 address, u32 size)
{
    u32 offset = address - 0x80000000u;
    return offset < GC_MEM1_SIZE && size <= GC_MEM1_SIZE - offset;
}

static u32 section_address(u32 module, const GcRelSection *section)
{
    u32 table = rd32(module + 0x10u);
    u32 index = section->index > section->variant_index ? section->index : section->variant_index;
    if (index >= rd32(module + 0xcu) || !live_ram(table, (index + 1u) * 8u)) return 0;
    if (section->variant_size && rd32(table + section->variant_index * 8u + 4u) != section->variant_size) return 0;
    u32 slot = table + section->index * 8u;
    if (rd32(slot + 4u) != section->size) return 0;
    u32 addr = rd32(slot) & ~1u;
    return live_ram(addr, section->size) ? addr : 0;
}

/* Unlink removes a module from the OS list, but it doesn't erase its relocated
 * instructions. A destructor can still execute there before the arena is reused.
 * Remember only images seen executing while linked. Require the original module
 * ID, identical section table AND byte-identical text before using one again. */
typedef struct {
    const GcRelSection *text;
    u32 module, table, bytes, base;
    u8 *image;
    u32 *refs;
} Resident;
static Resident s_seen[MODULE_LIST_LIMIT];
static u32 s_count;

static void remember(u32 module, const GcRelSection *text, u32 base)
{
    u32 count = rd32(module + 12u), table = rd32(module + 16u);
    if (!count || count > 256u || !live_ram(table, count * 8u)) return;
    /* Drop superseded mappings, including a differently sized overlay in
     * the same arena. The total text retained is then bounded by MEM1. */
    for (u32 i = 0; i < s_count;) {
        Resident *r = &s_seen[i];
        if (r->text == text && r->module == module && r->base == base && r->table == table) return;
        if (r->text == text || (base < r->base + r->text->size && r->base < base + text->size)) {
            if (!--*r->refs) free(r->refs);
            s_seen[i] = s_seen[--s_count];
        } else i++;
    }
    if (s_count == MODULE_LIST_LIMIT) return;
    u32 bytes = count * 8u;
    u32 *refs = malloc(sizeof *refs + bytes + text->size);
    if (!refs) return;
    *refs = 1;
    u8 *image = (u8 *)(refs + 1);
    memcpy(image, gc_ram_read(table, bytes), bytes);
    memcpy(image + bytes, gc_ram_read(base, text->size), text->size);
    Resident saved = {text, module, table, bytes, base, image, refs};
    s_seen[s_count++] = saved;
}

static int intact(const Resident *r)
{
    return rd32(r->module) == r->text->module && rd32(r->module + 12u) == r->bytes / 8u &&
           rd32(r->module + 16u) == r->table &&
           !memcmp(r->image, gc_ram_read(r->table, r->bytes), r->bytes) &&
           !memcmp(r->image + r->bytes, gc_ram_read(r->base, r->text->size), r->text->size);
}

static u32 live_section(const GcRelSection *section)
{
    u32 module = rd32(OS_MODULE_LIST);
    for (u32 n = 0; n < MODULE_LIST_LIMIT && live_ram(module, 0x14u); n++, module = rd32(module + 4u)) {
        if (rd32(module) == section->module) {
            u32 address = section_address(module, section);
            if (address) return address;
        }
    }
    for (u32 i = 0; i < s_count; i++) {
        const Resident *r = &s_seen[i];
        if (section->module == r->text->module && intact(r)) {
            u32 address = section_address(r->module, section);
            if (address) return address;
        }
    }
    return 0;
}

u32 gc_rel_addr(u32 address)
{
    /* The generated table orders non-overlapping sections by translation address. */
    unsigned lo = 0, hi = gc_rel_section_count;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2u;
        if (gc_rel_sections[mid].address <= address) lo = mid + 1u;
        else hi = mid;
    }
    if (!lo) return address;
    const GcRelSection *section = &gc_rel_sections[lo - 1u];
    u32 offset = address - section->address;
    if (offset >= section->size) return address;
    u32 live = live_section(section);
    if (!live) gc_stop("rel_section", "the translated address has no loaded REL section", address);
    return live + offset;
}

u32 gc_rel_entry(u32 address)
{
    if (!gc_rel_section_count) return address;
    u32 module = rd32(OS_MODULE_LIST);
    for (u32 n = 0; n < MODULE_LIST_LIMIT && live_ram(module, 0x14u); n++, module = rd32(module + 4u)) {
        u32 id = rd32(module);
        for (unsigned i = 0; i < gc_rel_section_count; i++) {
            const GcRelSection *section = &gc_rel_sections[i];
            if (!section->executable || section->module != id) continue;
            u32 live = section_address(module, section);
            if (live && address - live < section->size) {
                remember(module, section, live);
                return section->address + (address - live);
            }
        }
    }
    for (u32 i = 0; i < s_count; i++) {
        const Resident *r = &s_seen[i];
        if (address - r->base < r->text->size && intact(r))
            return r->text->address + (address - r->base);
    }
    return address;
}

/* Remembered text images are immutable, including those for unlinked RELs. */
typedef struct RelSave { u32 count; Resident entries[MODULE_LIST_LIMIT]; } RelSave;

void *gc_rel_capture(void)
{
    RelSave *r = malloc(sizeof *r);
    if (!r) return NULL;
    r->count = s_count;
    memcpy(r->entries, s_seen, s_count * sizeof *s_seen);
    for (u32 i = 0; i < s_count; i++) ++*s_seen[i].refs;
    return r;
}

void gc_rel_release(void *saved)
{
    RelSave *r = saved;
    if (!r) return;
    for (u32 i = 0; i < r->count; i++)
        if (!--*r->entries[i].refs) free(r->entries[i].refs);
    free(r);
}

void gc_rel_restore(void *saved)
{
    RelSave *r = saved;
    for (u32 i = 0; i < s_count; i++)
        if (!--*s_seen[i].refs) free(s_seen[i].refs);
    s_count = r->count;
    memcpy(s_seen, r->entries, s_count * sizeof *s_seen);
    for (u32 i = 0; i < s_count; i++) ++*s_seen[i].refs;
}
