/* Some SCIV shader packs predate the generated fetch_semantics column.
 * Use the XG patch table in the live vertex container, the same mapping
 * as shader_cuse.xg_fetch_semantics. A shader may fetch one element twice
 * or declare an optional input missing from a particular mesh. */
static XbDecl *xg_draw_decl(XbDecl *source, const XbShader *vs)
{
    static __declspec(thread) XbDecl mapped;
    static LONG reported;
    if (!source || !vs || !vs->n_inputs || vs->n_inputs > 32 || source == &s_from_fetch ||
        (source->n >= vs->n_inputs && !vs->fetch_semantics[0]) ||
        !s_bound_vs || (rd32(s_bound_vs) & 15u) != 6u) return source;
    u32 c = s_bound_vs + 0x368u;
    if ((rd32(c) >> 8) != 0x102a11u) return source;
    u32 size = rd32(c + 4u), start = rd32(c + 24u);
    if (!start || size > 0x100000u || size < 36u || start > size - 36u || !guest_readable(c, size)) return source;
    u32 prefix = rd32(c + start), skip = rd32(c + start + 24u), count = rd32(c + start + 28u);
    if (!count || skip > (size - start - 36u) / 4u) return source;
    u32 at = start + 36u + 4u * skip;
    if (count > (size - at) / 4u) return source;
    mapped.guest = source->guest;
    mapped.n = vs->n_inputs;
    unsigned found = 0;
    for (unsigned k = 0; k < mapped.n; ++k) {
        unsigned semantic = vs->fetch_semantics[k] ? vs->fetch_semantics[k] - 1u : 0x100u;
        for (u32 j = 0; !vs->fetch_semantics[k] && j < count; ++j) {
            u32 word = rd32(c + at + j * 4u);
            if (prefix + 12u * (word & 0xfffu) + 1u == vs->fetch[k]) semantic = (word >> 12) & 255u;
        }
        unsigned e;
        for (e = 0; e < source->n; ++e)
            if ((unsigned)(source->el[e].usage | (source->el[e].index << 4)) == semantic) break;
        if (e < source->n) {
            mapped.el[k] = source->el[e];
            found++;
        } else {
            memset(&mapped.el[k], 0, sizeof mapped.el[k]);
            mapped.el[k].type = 0xffu;
        }
    }
    if (!found) return source;
    if (source->n < vs->n_inputs && !InterlockedExchange(&reported, 1))
        port_log("d3d XG shader %08x: %u declaration elements, %u fetches, %u matched\n",
                 s_vs_container, source->n, mapped.n, found);
    return &mapped;
}
