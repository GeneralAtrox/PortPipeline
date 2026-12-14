/* Private CD block command handlers included by sat_cd.c. */
static void play(u32 start, u32 at, u32 end, int repeat)
{
    sat_cdda_flush();
    g_quick = quick(start);
    g_play_vb = sat_vblank_count(), g_play_t0 = sat_sys_qpc();
    g_paced = 0, g_slow = 0;
    g_big = g_quick && end - at >= HOLD_SECTORS && sat_cd_instant(); /* a loading screen's if its picture is one (pace_blank) */
    if (g_big && (!g_screen || sat_vblank_count() - g_screen_vb >= SCREEN_GAP)) g_slow = 1, g_pace = (end - at + PACE_BLANKS - 1u) / PACE_BLANKS, g_pace_used = 0, g_asks = 0; /* until it is seen */
    g_play_start = start;
    g_pos = at;
    g_play_end = end;
    g_repeat = repeat;
    g_playing = 1;
    g_state = ST_PLAY;
}

static void stop(void)
{
    sat_cdda_flush();
    g_playing = 0;
    g_state = ST_PAUSE;
}

static void toc(void)
{
    u32 e[102];
    memset(e, 0xff, sizeof e);
    if (sat_disc_ntracks()) {
        for (u32 t = 1; t <= sat_disc_ntracks(); t++) e[t - 1] = (u32)sat_disc_track(t)->ctrl << 24 | sat_disc_track(t)->fad;
        e[99] = (u32)sat_disc_track(1)->ctrl << 24 | 1u << 16;
        e[100] = (u32)sat_disc_track(sat_disc_ntracks())->ctrl << 24 | sat_disc_ntracks() << 16;
        e[101] = (u32)0x01 << 24 | sat_disc_leadout();
    }
    for (int i = 0; i < 102; i++) e[i] = _byteswap_ulong(e[i]);
    xfer_bytes(e, sizeof e);
}

static void read_dir(u32 fid)
{
    SatFile root;
    if (fid == 0xffffffu || fid >= (u32)g_ndir || !(g_dir[fid].attr & 2)) {
        if (sat_disc_root(&root)) return;
        g_ndir = sat_disc_dir(root.dir_lba, root.size, g_dir, SAT_MAX_FILES);
    } else {
        SatFile d = g_dir[fid];
        g_ndir = sat_disc_dir(d.dir_lba, d.size, g_dir, SAT_MAX_FILES);
    }
}

static void put_file(u8 *o, const SatFile *f)
{
    u32 fad = _byteswap_ulong(f->fad), size = _byteswap_ulong(f->size);
    memcpy(o, &fad, 4);
    memcpy(o + 4, &size, 4);
    o[8] = f->gap, o[9] = f->unit, o[10] = f->fn, o[11] = f->attr;
}

/* Play: a start, end or mode of all ones keeps the one in force, so a start of 0xffffff resumes a paused play where it
 * stopped, with the same loop. The end in frame form is a sector count. */
static void cmd_play(u32 c3, u32 c4, u32 pos24)
{
    u32 epos = (c3 & 0xff) << 16 | c4, mode = c3 >> 8, start = g_play_start, at = g_pos, end = g_play_end;
    int fad = pos24 != 0xffffffu && (pos24 & 0x800000u);
    if (fad) {
        start = at = pos24 & 0xfffffu;
    } else if (pos24 != 0xffffffu) {
        u32 t0 = (pos24 >> 8) & 0xff;
        start = at = sat_disc_track(t0 ? t0 : 1) ? sat_disc_track(t0 ? t0 : 1)->fad : 150;
    }
    if (epos != 0xffffffu && (fad || (epos & 0x800000u))) {
        end = start + (epos & 0xfffffu);
    } else if (epos != 0xffffffu) {
        u32 t1 = (epos >> 8) & 0xff;
        end = t1 && t1 < sat_disc_ntracks() ? sat_disc_track(t1 + 1)->fad : sat_disc_leadout();
    }
    port_log("cd: play frames %u..%u from %u mode %02x at vertical blank %u\n", start, end, at, mode, sat_vblank_count());
    play(start, at, end, mode == 0xffu ? g_repeat : (int)(mode & 15u));
}

static u32 cmd_file(u32 cmd, u32 c1, u32 c2, u32 c3, u32 c4)
{
    u32 fid = (c3 & 0xff) << 16 | c4, pos24 = (c1 & 0xff) << 16 | c2;
    CdFilter *f = cdb_filter(c3 >> 8);
    u8 rec[SAT_MAX_FILES * 12];
    reply_state();
    switch (cmd) {
    case 0x70: case 0x71: read_dir(fid); return H_EFLS;
    case 0x72: g_cr[1] = (u16)(g_ndir > 2 ? g_ndir - 2 : 0), g_cr[2] = 0x0100, g_cr[3] = 2; return 0;
    case 0x73:
        if (fid == 0xffffffu) {
            for (int i = 0; i < g_ndir; i++) put_file(rec + 12 * i, &g_dir[i]);
            g_cr[1] = (u16)(g_ndir * 6);
            xfer_bytes(rec, (u32)g_ndir * 12u);
        } else if (fid < (u32)g_ndir) {
            put_file(rec, &g_dir[fid]);
            g_cr[1] = 6;
            xfer_bytes(rec, 12);
        }
        return H_DRDY;
    case 0x74:
        if (fid < (u32)g_ndir && f) {
            u32 first = g_dir[fid].fad + pos24, n = (g_dir[fid].size + 2047u) / 2048u - pos24;
            f->mode = 1, f->fad = first, f->count = n;
            cdb_connect_cd(c3 >> 8);
            play(first, first, first + n, 0);
            reply_state();
        }
        return 0;
    default: stop(); reply_state(); return H_EFLS; /* 0x75 abort file */
    }
}

static u32 cmd_filter(u32 cmd, u32 c1, u32 c2, u32 c3, u32 c4)
{
    CdFilter *f = cdb_filter(c3 >> 8);
    reply_state();
    switch (cmd) {
    case 0x30: cdb_connect_cd(c3 >> 8); break;
    case 0x31: g_cr[2] = (u16)(cdb_cd_selector() << 8); return 0;
    case 0x32: g_cr[2] = (u16)(cdb_last_part() << 8); return 0;
    case 0x40:
        if (f) f->fad = (c1 & 0xff) << 16 | c2, f->count = (c3 & 0xff) << 16 | c4;
        break;
    case 0x41:
        if (f) g_cr[0] |= (u16)(f->fad >> 16 & 0xff), g_cr[1] = (u16)f->fad, g_cr[2] = (u16)(f->count >> 16 & 0xff), g_cr[3] = (u16)f->count;
        return 0;
    case 0x42:
        if (f) f->chan = (u8)c1, f->smmask = (u8)(c2 >> 8), f->cimask = (u8)c2, f->fid = (u8)c3, f->smval = (u8)(c4 >> 8), f->cival = (u8)c4;
        break;
    case 0x44:
        if (f && (c1 & 0x80)) memset(f, 0, offsetof(CdFilter, ctrue));
        else if (f) f->mode = (u8)c1;
        break;
    case 0x45: if (f) g_cr[0] |= f->mode; return 0;
    case 0x46:
        if (f && (c1 & 1)) f->ctrue = (u8)(c2 >> 8);
        if (f && (c1 & 2)) f->cfalse = (u8)c2;
        break;
    case 0x47: if (f) g_cr[1] = (u16)(f->ctrue << 8 | f->cfalse); return 0;
    default: /* 0x48 reset selector */
        if ((c1 & 0xff) == 0) cdb_delete(c3 >> 8, 0, 0xffff);
        else cdb_reset((c1 & 0xfb) != 0);
        break;
    }
    return H_ESEL;
}

static u32 cmd_buffer(u32 cmd, u32 c1, u32 c2, u32 c3, u32 c4)
{
    u32 sel = c3 >> 8;
    reply_state();
    switch (cmd) {
    case 0x50: g_cr[1] = CD_BLOCKS, g_cr[2] = CD_SELECTORS << 8, g_cr[3] = (u16)cdb_free(); return 0;
    case 0x51: g_cr[3] = (u16)cdb_count(sel); return 0;
    case 0x52: g_actual = cdb_actual_size(sel, c2, c4); return H_ESEL;
    case 0x53: g_cr[0] |= (u16)(g_actual >> 17 & 0xff), g_cr[1] = (u16)(g_actual >> 1); return 0;
    case 0x54: {
        u32 fad = 0;
        u8 fn = 0, cn = 0, sm = 0, ci = 0;
        if (cdb_info(sel, c2 & 0xff, &fad, &fn, &cn, &sm, &ci))
            g_cr[0] |= (u16)(fad >> 16 & 0xff), g_cr[1] = (u16)fad, g_cr[2] = (u16)(fn << 8 | cn), g_cr[3] = (u16)(sm << 8 | ci);
        return 0;
    }
    case 0x60:
        cdb_set_lengths((c1 & 0xff) == 0xff ? -1 : (int)(c1 & 0xff), (c2 >> 8) == 0xff ? -1 : (int)(c2 >> 8));
        return H_ESEL;
    case 0x61: case 0x63: xfer_blocks(sel, c2, c4, cmd == 0x63); return H_DRDY;
    default: cdb_delete(sel, c2, c4); return H_EHST; /* 0x62: the host's I/O with the buffer is over */
    }
}

static u32 command(void)
{
    u32 c1 = g_cr[0], c2 = g_cr[1], c3 = g_cr[2], c4 = g_cr[3], cmd = c1 >> 8, pos24 = (c1 & 0xff) << 16 | c2;
    if ((cmd >= 0x30 && cmd <= 0x32) || (cmd >= 0x40 && cmd <= 0x48 && cmd != 0x43)) return cmd_filter(cmd, c1, c2, c3, c4);
    if ((cmd >= 0x50 && cmd <= 0x54) || cmd == 0x60 || (cmd >= 0x61 && cmd <= 0x63)) return cmd_buffer(cmd, c1, c2, c3, c4);
    if (cmd >= 0x70 && cmd <= 0x75) return cmd_file(cmd, c1, c2, c3, c4);
    switch (cmd) {
    case 0x00: status_regs(); g_cr[0] &= (u16)~(ST_PERIODIC << 8); return 0; /* a command's answer: Robo Pit starts its music only on a status of exactly "paused" */
    case 0x01: reply_state(); g_cr[1] = 0x0201, g_cr[3] = 0x0400; return 0;
    case 0x02: reply_state(); g_cr[1] = 0x00cc; toc(); return H_DRDY;
    case 0x03:
        reply_state();
        g_cr[2] = (u16)(1u << 8 | (c1 & 0xff ? 0u : (sat_disc_leadout() >> 16) & 0xff));
        g_cr[3] = (u16)(c1 & 0xff ? 0u : sat_disc_leadout() & 0xffff); /* a session's start is its LBA (0): the game adds the 150 */
        return 0;
    case 0x04:
        if (c1 & 1) stop(), cdb_reset(1);
        reply_state();
        return H_ESEL;
    case 0x06: {
        int active = xfer_active();
        u32 n = xfer_end();
        reply_state();
        g_cr[0] |= active ? (u16)((n >> 17) & 0xff) : 0xff;
        g_cr[1] = active ? (u16)((n >> 1) & 0xffff) : 0xffff;
        g_hirq &= ~(u32)H_DRDY;
        return H_EHST;
    }
    case 0x10: cmd_play(c3, c4, pos24); reply_state(); return 0;
    case 0x11: /* seek: 0xffffff pauses where the play is (a game's pause; play 0xffffff resumes it) */
        if (pos24 != 0xffffffu) {
            if (pos24 & 0x800000u) g_pos = pos24 & 0xfffffu;
            else {
                const SatTrack *track = sat_disc_track((pos24 >> 8) & 0xffu);
                if (track) g_pos = track->fad;
            }
        }
        stop(); reply_state(); return 0;
    case 0xe0: reply_state(); return H_EFLS;
    case 0xe1: reply_state(); g_cr[1] = 4; return 0;
    default: {
        static u32 seen[8];
        static int n;
        int known = 0;
        for (int i = 0; i < n; i++) known |= seen[i] == cmd;
        if (!known && n < 8) {
            seen[n++] = cmd;
            port_log("cd: command %02x is not implemented (rejected)\n", cmd);
        }
        g_cr[0] = 0xff00, g_cr[1] = g_cr[2] = g_cr[3] = 0;
        return 0;
    }
    }
}
