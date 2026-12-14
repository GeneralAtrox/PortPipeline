/* Optional private symbol index from tools/pdb_retail_audit.py. Read it
 * only for a stop, relative to the executable, never on the draw path. */
#if defined(XB_D3D_STATES_2417) && XB_D3D_STATES_2417 == 0x826e4538u
static void retail_stack(void)
{
    wchar_t path[MAX_PATH];
    DWORD len = GetModuleFileNameW(NULL, path, MAX_PATH);
    if (!len || len >= MAX_PATH) return;
    wchar_t *leaf = wcsrchr(path, L'\\');
    if (!leaf || (size_t)(leaf - path) + 1 + _countof(L"decomp\\retail\\stack.tsv") > MAX_PATH) return;
    wcscpy_s(leaf + 1, MAX_PATH - (size_t)(leaf + 1 - path), L"decomp\\retail\\stack.tsv");
    FILE *map = NULL;
    if (_wfopen_s(&map, path, L"rb") || !map) return;
    char line[2048];
    char (*labels)[256] = calloc(40, sizeof *labels);
    if (labels) {
        unsigned n = s_depth < 40 ? s_depth : 40;
        while (fgets(line, sizeof line, map)) {
            char *end;
            u32 addr = (u32)strtoul(line, &end, 16);
            if (end != line + 8 || *end != '\t') continue;
            line[strcspn(line, "\r\n")] = 0;
            for (unsigned i = 0; i < n; ++i)
                if (xb_caller(i) == addr) strncpy_s(labels[i], sizeof labels[i], end + 1, _TRUNCATE);
        }
        for (unsigned i = 0; i < n; ++i)
            if (labels[i][0]) port_log("guest #%u %08x %s\n", i, xb_caller(i), labels[i]);
        free(labels);
    }
    fclose(map);
}
#endif
