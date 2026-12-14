/* Native field sampling for the fixed-clock verification suite. Output
   goes to the caller's isolated working directory, never to userdata. */
static const char *field_list;
static FILE *field_log;
static unsigned next_field;
static int field_shift, field_bg;

static unsigned read_field(void)
{
    char *end;
    if (!*field_list) return 0;
    unsigned long value = strtoul(field_list, &end, 10);
    if (!value || (*end && *end != ',')) port_exit("invalid --check-fields", 2);
    field_list = *end ? end+1 : end;
    return value;
}

static int sample_field(void)
{
    if (!field_log) {
        if (!g_gfx.headless || !host_fixed_clock()) port_exit("--check-fields requires fixed headless", 2);
        field_log = fopen("fields.tsv", "wx");
        if (!field_log) port_exit("cannot create fields.tsv", 2);
        next_field = read_field();
    }
    field_shift = gen_wide.shift_a;
    field_bg = gen_wide.shift_b;
    return frames+1 == next_field;
}

static void record_field(unsigned frame, unsigned w, unsigned h)
{
    if (gen_border_side) field_shift = field_bg = gen_border_side;
    if (fprintf(field_log, "%u\t%u\t%u\t%d\t%d\t%d\t%d\n", frame, w, h,
                field_shift, field_bg, gen_view.cover, gen_view.still) < 0)
        port_exit("field log failed", 2);
    if (frame != next_field) return;
    char path[48];
    snprintf(path, sizeof path, "%u.bmp", frame);
    if (!console_capture_bmp(path)) port_exit("field capture failed", 2);
    snprintf(path, sizeof path, "%u.bin", frame);
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(work_ram, 65536, 1, f) != 1 || fwrite(vram, 65536, 1, f) != 1 ||
        fclose(f)) port_exit("field memory capture failed", 2);
    next_field = read_field();
    if (next_field && next_field <= frame) port_exit("field list must be ascending", 2);
}
