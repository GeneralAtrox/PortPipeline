/* Directory entries and end-of-search are observations too. A later
 * boot may already have populated the cache being enumerated. */
static u32 next_file(XbCpu *c, XbpObj *o, u32 s, WIN32_FIND_DATAA *fd)
{
    char p[MAX_PATH + 64];
    u32 first = 0;
    if (KARG(9) && s_find[s] && s_find[s] != INVALID_HANDLE_VALUE) FindClose(s_find[s]), s_find[s] = NULL;
    if (!s_find[s]) {
        char base[MAX_PATH + 64];
        host(o->name, base, sizeof base);
        if (isolated && strpbrk(s_mask[s], "\\/:")) return 0xC0000033u;
        sprintf_s(p, sizeof p, "%s\\%s", base, s_mask[s][0] ? s_mask[s] : "*");
        s_find[s] = FindFirstFileA(p, fd), first = 1;
        find_index[s] = s_find[s] == INVALID_HANDLE_VALUE ? ~0u : 1u;
        if (s_find[s] == INVALID_HANDLE_VALUE) return 0xC000000Fu; /* NO_SUCH_FILE */
    } else if (s_find[s] == INVALID_HANDLE_VALUE || !FindNextFileA(s_find[s], fd)) {
        return 0x80000006u; /* NO_MORE_FILES */
    }
    if (!first) ++find_index[s];
    while (!strcmp(fd->cFileName, ".") || !strcmp(fd->cFileName, "..")) {
        if (!FindNextFileA(s_find[s], fd)) return first ? 0xC000000Fu : 0x80000006u;
        ++find_index[s];
    }
    return 0;
}

/* NtQueryDirectoryFile(h, event, apc, ctx, iosb, info, length, class, mask, restart): one FILE_DIRECTORY_INFORMATION
 * (class 1; the name in single bytes) per call. */
u32 xbp_hdd_list(XbCpu *c, XbpObj *o)
{
    u32 s = o->a % SLOTS, iosb = KARG(4), info = KARG(5), len = KARG(6);
    WIN32_FIND_DATAA fd = {0};
    char m[64];
    if (KARG(8) && xbp_astr(KARG(8), m, sizeof m) > 0) strcpy_s(s_mask[s], sizeof s_mask[0], m);
    u32 result = xbp_state_loading ? 0 : next_file(c, o, s, &fd);
    xbp_state_event(&result, sizeof result);
    if (xbp_state_loading) writer[s] = 1, s_last[s][0] = 0; /* rw_hdd_settle takes the listing up again */
    if (result) return fail(iosb, result);
    xbp_state_event(&fd, sizeof fd);
    fd.cFileName[MAX_PATH - 1] = 0;
    u32 nl = (u32)strlen(fd.cFileName);
    if (xbp_state_loading) strcpy_s(s_last[s], sizeof s_last[0], fd.cFileName);
    if (len < 64u + nl) return fail(iosb, 0x80000005u); /* BUFFER_OVERFLOW */
    for (u32 i = 0; i < 64u; i += 4u) wr32(info + i, 0);
    FILETIME t3[3] = {fd.ftCreationTime, fd.ftLastAccessTime, fd.ftLastWriteTime};
    times(info + 8u, t3);
    u64 size = (u64)fd.nFileSizeLow | (u64)fd.nFileSizeHigh << 32;
    wr32(info + 40u, (u32)size), wr32(info + 44u, (u32)(size >> 32));
    wr32(info + 48u, (u32)((size + 0x3FFFu) & ~0x3FFFull)), wr32(info + 52u, (u32)(((size + 0x3FFFu) & ~0x3FFFull) >> 32));
    wr32(info + 56u, fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? 0x10u : 0x80u), wr32(info + 60u, nl);
    for (u32 i = 0; i < nl; i++) wr8(info + 64u + i, (u8)fd.cFileName[i]);
    wr32(iosb, 0), wr32(iosb + 4u, 64u + nl);
    return 0;
}
