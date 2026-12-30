/* The title's heap reserves virtual address space, then commits and decommits
 * individual pages. Keep a separate user address range for these reservations.
 * The contiguous host view lets a file read or memcpy span discontiguous
 * physical pages. Every committed page owns one frame in the same 64 MB pool.
 * Included by xbp_kernel_mem.c after the physical page allocator. */
#define VM_BASE XBP_RAM_SIZE
#define VM_ADDR(p) (VM_BASE + ((p) << 12))
#define VM_PAGE(a) (((a) - VM_BASE) >> 12)
#define VM_HAS(a) ((a) - VM_BASE < XBP_RAM_SIZE)

extern u8 *xbp_vm;
static u32 s_vm_base[PAGES], s_vm_len[PAGES], s_vm_prot[PAGES];
u32 xbp_vm_frame[PAGES];
static u32 s_vm_reserved, s_vm_committed;
u32 xbp_vm_alias[PAGES]; /* physical frame to virtual address, zero if identity mapped */
/* Indexed by the full guest page number. Only RAM, KSEG and committed
 * virtual ranges have nonzero entries. Track the next page too, so unaligned
 * accesses can't spill into a virtual alias. Derived, never serialized.
 * A committed page of the title's virtual range has a span too: xbp_vm is
 * xbp_mem + VM_BASE (xbp_mem.c), so it is read straight at xbp_mem + addr. */
u16 xbp_direct_span[1u << 20];

static void vm_span_virtual(u32 i)
{
    xbp_direct_span[(VM_BASE >> 12) + i] = !xbp_vm_frame[i] ? 0 :
        i + 1u < PAGES && xbp_vm_frame[i + 1u] ? 8192 : 4096;
}

static void vm_virtual_changed(u32 i)
{
    vm_span_virtual(i);
    if (i) vm_span_virtual(i - 1u);
}

static void vm_span(u32 page)
{
    const u32 data = (XBP_KRES + XBP_K_DATA) >> 12, end = (XBP_KRES + XBP_K_TLS) >> 12;
    /* Keep the kernel data exports slow, including splits into KeTickCount. */
    xbp_direct_span[(XBP_KSEG >> 12) + page] =
        (page >= data && page < end) || xbp_vm_alias[page] ? 0 :
        page + 1u < PAGES && page + 1u != data && !xbp_vm_alias[page + 1u] ? 8192 : 4096;
    if (page < 16u) return;
    xbp_direct_span[page] = xbp_vm_alias[page] ? 0 :
        page + 1u < PAGES && !xbp_vm_alias[page + 1u] ? 8192 : 4096;
}

static void vm_alias(u32 page, u32 address)
{
    xbp_vm_alias[page] = address;
    vm_span(page);
    if (page) vm_span(page - 1u);
}

static void vm_spans_init(void)
{
    for (u32 i = 0; i < PAGES; i++) vm_span(i);
    for (u32 i = 0; i < PAGES; i++) vm_span_virtual(i);
}

u8 *xbp_vm_view(u32 addr, u32 bytes)
{
    u32 off = addr - VM_BASE;
    if (off >= XBP_RAM_SIZE || bytes > XBP_RAM_SIZE - off || !xbp_vm_frame[off >> 12]) return NULL;
    for (u32 p = (off >> 12) + 1; p < (off + bytes + 4095u) >> 12; p++)
        if (!xbp_vm_frame[p]) return NULL;
    return xbp_vm + off;
}

static u32 vm_reserve(u32 pb, u32 ps, u32 size, int top)
{
    u32 n = (size + 4095u) >> 12;
    if (!n || n > PAGES) return 0xC0000017u;
    for (u32 d = 0; d <= PAGES - n; d += 16u) {
        u32 p = top ? (PAGES - n - d) & ~15u : d, i;
        for (i = 0; i < n && !s_vm_base[p + i]; i++) {}
        if (i != n) continue;
        s_vm_len[p] = n;
        s_vm_reserved += n;
        for (i = 0; i < n; i++) s_vm_base[p + i] = VM_ADDR(p);
        wr32(pb, VM_ADDR(p)), wr32(ps, n << 12);
        return 0;
    }
    return 0xC0000017u;
}

static int vm_range(u32 a, u32 size, u32 *p, u32 *end)
{
    if (!size || size > XBP_RAM_SIZE - (a - VM_BASE)) return 0;
    *p = VM_PAGE(a);
    *end = VM_PAGE(a + size - 1u) + 1u;
    return s_vm_base[*p] && s_vm_base[*p] == s_vm_base[*end - 1u];
}

static u32 vm_commit(u32 pb, u32 ps, u32 a, u32 size, u32 prot)
{
    u32 p, end, need = 0, frame = XBP_KRES >> 12;
    if (!vm_range(a, size, &p, &end)) return 0xC0000018u;
    for (u32 i = p; i < end; i++) need += !xbp_vm_frame[i];
    /* Check first, so a failed commit never leaves a partially backed range. */
    for (u32 i = frame; need && i; ) need -= !s_used[--i];
    if (need) {
        if (s_fails < 8u) port_log("memory: commit at %08x short by %u pages\n", a, need);
        return s_fails++, 0xC0000017u;
    }
    for (u32 i = p; i < end; i++) {
        if (xbp_vm_frame[i]) continue;
        while (s_used[--frame]) {}
        take(frame, 1);
        s_kind[frame] = KM_VIRTUAL;
        xbp_vm_frame[i] = frame << 12;
        vm_alias(frame, VM_ADDR(i));
        s_vm_prot[i] = prot;
        xbp_dirty_offset(VM_ADDR(i), 4096);
        memset(xbp_vm + (i << 12), 0, 4096u);
        vm_virtual_changed(i);
        s_vm_committed++;
    }
    wr32(pb, VM_ADDR(p)), wr32(ps, (end - p) << 12);
    return 0;
}

static u32 vm_free(u32 pb, u32 ps, u32 type)
{
    u32 a = rd32(pb), size = rd32(ps), p = VM_PAGE(a), end;
    if (type == 0x8000u || !size) {
        if (!s_vm_len[p] || a != VM_ADDR(p)) return 0xC000009Fu;
        size = s_vm_len[p] << 12;
    }
    if ((type != 0x8000u && type != 0x4000u) || !vm_range(a, size, &p, &end)) return 0xC000000Du;
    for (u32 i = p; i < end; i++) {
        if (xbp_vm_frame[i]) {
            vm_alias(xbp_vm_frame[i] >> 12, 0);
            release(xbp_vm_frame[i]);
            xbp_vm_frame[i] = s_vm_prot[i] = 0;
            vm_virtual_changed(i);
            s_vm_committed--;
        }
        if (type == 0x8000u) s_vm_base[i] = 0;
    }
    if (type == 0x8000u) s_vm_reserved -= s_vm_len[p], s_vm_len[p] = 0;
    wr32(pb, VM_ADDR(p)), wr32(ps, (end - p) << 12);
    return 0;
}

static u32 vm_protect(u32 pb, u32 ps, u32 protect, u32 old)
{
    u32 p, end;
    if (!vm_range(rd32(pb), rd32(ps), &p, &end)) return 0xC000000Du;
    for (u32 i = p; i < end; i++) if (!xbp_vm_frame[i]) return 0xC0000018u;
    wr32(old, s_vm_prot[p]);
    for (u32 i = p; i < end; i++) s_vm_prot[i] = protect;
    wr32(pb, VM_ADDR(p)), wr32(ps, (end - p) << 12);
    return 0;
}

static u32 vm_query(u32 a, u32 mbi)
{
    u32 p = VM_PAGE(a), end = p + 1u, base = s_vm_base[p], prot = s_vm_prot[p];
    while (end < PAGES && s_vm_base[end] == base && s_vm_prot[end] == prot) end++;
    wr32(mbi, VM_ADDR(p)), wr32(mbi + 4u, base), wr32(mbi + 8u, base ? 4u : 0u);
    wr32(mbi + 12u, (end - p) << 12);
    wr32(mbi + 16u, !base ? 0x10000u : xbp_vm_frame[p] ? 0x1000u : 0x2000u);
    wr32(mbi + 20u, prot), wr32(mbi + 24u, base ? 0x20000u : 0u);
    return 0;
}
