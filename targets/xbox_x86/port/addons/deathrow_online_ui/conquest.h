/* The retail profile and campaign use different currencies. 344a0
 * updates campaign Cr. f2e10 awards profile UCr. Only the latter is
 * a delta against a local file, never a replacement from the host. */
typedef struct DroReceipt {
    u32 tick, seq, slot, bytes;
    char name[64];
    u8 data[DRO_CON_MAX];
} DroReceipt;

static struct {
    DroReceipt pending[8];
    u32 head, count, last_tick, ordinal;
    u32 signing;
    u8 profile[DRO_SAV_MAX];
    u32 profile_size, icon_size;
    u8 icon[4096];
} conquest;

static int dro_store(const u8 *data, u32 len, int shared, void *user)
{
    (void)user;
    const DroReceipt *r = (const DroReceipt *)data;
    if (len != sizeof *r || !dro_storage()) return 0;
    char dir[MAX_PATH];
    sprintf_s(dir, sizeof dir, "%s\\%.12s", dro_root, r->name);
    if (!dro_directory(dir)) return 0;
    if (shared) {
        static const wchar_t meta[] = L"\xfeffName=BlitzCoop\r\n";
        char path[MAX_PATH];
        sprintf_s(path, sizeof path, "%s\\BlitzCoop.sav", dir);
        if (!conquest.profile_size ||
            !dro_write(DRO_DIR "\\SaveMeta.xbx", (const u8 *)meta, sizeof meta - 2)) return 0;
        if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) {
            if (GetLastError() != ERROR_FILE_NOT_FOUND ||
                !dro_write(DRO_DIR "\\BlitzCoop.sav", conquest.profile, conquest.profile_size)) return 0;
            if (conquest.icon_size)
                dro_write(DRO_DIR "\\SaveImage.xbx", conquest.icon, conquest.icon_size);
        }
    }
    if (!dro_write(r->name, r->data, r->bytes)) return 0;
    port_log("deathrow: saved %s tick=%u %s=%u\n", r->name, r->tick,
             shared ? "Cr" : "UCr", dro_word(r->data + (shared ? 28 : DRO_BALANCE)));
    return 1;
}

static void dro_save_flush(void)
{
    if (xbp_state_loading || np_silent()) return;
    while (conquest.count) {
        DroReceipt *r = &conquest.pending[conquest.head];
        int result = mp_save_commit_confirmed(r->tick, r->seq, (const u8 *)r, sizeof *r, r->slot != 0);
        if (result == MP_SAVE_LATER) return;
        conquest.head = (conquest.head + 1) % _countof(conquest.pending);
        --conquest.count;
    }
}

static void dro_offer(u32 slot, const char *name, const u8 *data, u32 bytes)
{
    if (xbp_state_loading || np_silent() || xbp_net_catching_up() || !bytes || bytes > DRO_CON_MAX) return;
    dro_save_flush();
    if (conquest.count == _countof(conquest.pending)) {
        port_log("deathrow: save queue full, check the save directory\n");
        return;
    }
    u32 tick = xbp_frame_number() + 1;
    if (conquest.last_tick != tick) conquest.last_tick = tick, conquest.ordinal = 0;
    DroReceipt *r = &conquest.pending[(conquest.head + conquest.count++) % _countof(conquest.pending)];
    r->tick = tick;
    r->seq = tick * 16 + ++conquest.ordinal;
    r->slot = slot;
    r->bytes = bytes;
    strcpy_s(r->name, sizeof r->name, name);
    memcpy(r->data, data, bytes);
    dro_save_flush();
}

/* 41890 builds these twelve controller assignments at launch. They are
 * outside the signed .con. Three means unassigned. f3430 counts humans
 * from these slots and applies the chosen difficulty for that count. */
static int dro_solo(u8 *p, u32 *n, void *user)
{
    (void)user;
    if (*n != 12 * sizeof(u32)) return 0;
    const u32 none = 3;
    for (u32 i = 1; i < 12; ++i) memcpy(p + i * 4, &none, 4);
    return 1;
}

static void dro_update_profile(XbCpu *cpu, u32 id, u32 delta);

static void dro_campaign(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)ctx;
    u32 profile = rd32(cpu->esp + 4);
    orig(cpu);
    if (profile != DRO_PROFILE || !cpu->eax || rd32(profile + 0x450)) return;
    if (!xbp_net_active()) {
        if (addr == 0xfbb80 && !memcmp(xbp_ram(profile, 20), "BlitzCoop", 10)) {
            u32 n = 48;
            if (mp_save_on_load(xbp_ram(0x5653a4, n), &n) == 1)
                port_log("deathrow: solo Conquest slot=%u Cr=%u\n", rd32(DRO_SLOT), rd32(DRO_CR));
        }
        return;
    }
    u32 id = rd32(DRO_SLOT);
    if (!id || id > 50) return;
    char name[48];
    sprintf_s(name, sizeof name, DRO_DIR "\\%u.con", id);
    u8 image[DRO_CON_MAX];
    u32 n = dro_file(cpu, name + 13, image, sizeof image, 0);
    if (n >= 0x258 && n < sizeof image && dro_word(image + 32) == id) {
        dro_offer(id, name, image, n);
        dro_update_profile(cpu, id, 0);
    } else port_log("deathrow: incomplete campaign %u (%u bytes)\n", id, n);
}

static void dro_result(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr; (void)ctx;
    int settlement = xbp_net_active() && rd32(DR_MODE) == 1 && rd32(DRO_SLOT);
    orig(cpu);
    if (!settlement) return;
    /* The league has settled the result. Use the same serializer as
     * Create and Quit/Save even if the room closes before the next menu. */
    XbCpu call = *cpu;
    u32 profile = DRO_PROFILE;
    xbp_guest_call(&call, 0xfb9d0, 1, &profile);
}

/* Keep each local .sav out of the session. Invoke the title's ordinary
 * XCalculateSignature API with a private scratch frame. Clear its 7c-byte
 * workspace just before XAPI releases it, so freed heap contents cannot
 * vary with the local balance. No peer data is signed here. */
static void dro_release_signature(XbCpu *cpu, u32 addr, void *ctx)
{
    (void)addr; (void)ctx;
    if (conquest.signing && rd32(cpu->esp) == 0x18d8ef && rd32(cpu->esp + 4) == conquest.signing)
        memset(xbp_ram(conquest.signing, 0x7c), 0, 0x7c);
}

static int dro_signature(XbCpu *cpu, const u8 *data, u32 n, u8 out[DRO_SIG])
{
    XbCpu call = *cpu;
    u8 backup[DRO_SAV_MAX + 1024];
    u32 base = call.esp - sizeof backup;
    u8 *area = xbp_ram(base, sizeof backup);
    if (!area) return 0;
    memcpy(backup, area, sizeof backup);
    call.esp = base + 1024;
    memcpy(area + 1024, data, n);
    const u32 flags = 0;
    u32 handle = xbp_guest_call(&call, 0x18d903, 1, &flags);
    int ok = handle != ~0u && handle != 0;
    if (ok) {
        const u32 update[] = {handle, call.esp + DRO_SIG, n - DRO_SIG};
        const u32 finish[] = {handle, call.esp};
        xbp_guest_call(&call, 0x18d88c, 3, update);
        conquest.signing = handle;
        ok = !xbp_guest_call(&call, 0x18d8a6, 2, finish);
        conquest.signing = 0;
        memcpy(out, area + 1024, DRO_SIG);
    }
    memcpy(area, backup, sizeof backup);
    return ok;
}

static void dro_award(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr; (void)ctx;
    u32 before = rd32(DRO_UCR);
    orig(cpu);
    if (!xbp_net_active() || rd32(DR_MODE) != 1 || rd32(DRO_UCR) <= before) return;
    u32 delta = rd32(DRO_UCR) - before;
    dro_update_profile(cpu, 0, delta);
}

/* A signed profile stores the next free campaign ID. Advance that field
 * without replacing the player's own playlist, unlocks or other settings. */
static void dro_update_profile(XbCpu *cpu, u32 id, u32 delta)
{
    const char *name = !id && *dro_personal ? dro_personal : DRO_DIR "\\BlitzCoop.sav";
    u8 image[DRO_SAV_MAX], check[DRO_SIG];
    u32 n = dro_storage() ? dro_read(name, image, sizeof image) : 0;
    int valid = n >= 780 && (n - 780) % 176 == 0;
    if (!valid) {
        n = conquest.profile_size;
        memcpy(image, conquest.profile, n);
    }
    /* Call the same two XAPI operations on all copies, even on I/O
     * failure. Only the host-side receipt depends on the local bytes. */
    if (n < 780) return;
    int verified = dro_signature(cpu, image, n, check) && !memcmp(check, image, DRO_SIG);
    u32 offset = id ? DRO_SIG + 0x110 : DRO_BALANCE;
    u32 balance = dro_word(image + offset);
    u32 total = id ? (id >= balance ? id + 1 : balance) : balance + delta;
    memcpy(image + offset, &total, 4);
    int signed_ok = dro_signature(cpu, image, n, image);
    if (id && total == balance) return;
    if (signed_ok && valid && verified && total >= balance)
        dro_offer(0, name, image, n);
    else port_log("deathrow: cannot update local profile, original preserved\n");
}

static const MpSavePolicy dro_policy = {"deathrow", dro_seed, dro_store, dro_solo};

static void dro_profile(XbCpu *cpu)
{
    memset(&conquest, 0, sizeof conquest);
    mp_save_register(&dro_policy, cpu);
    memcpy(xbp_ram(DRO_PROFILE, 20), "BlitzCoop", 10);
    const u32 profile[] = {DRO_PROFILE, 1};
    XbCpu call = *cpu;
    u32 n;
    const u8 *setup = np_setup(np_current(), &n);
    if (xbp_guest_call(&call, 0xfab70, 2, profile))
        conquest.profile_size = dro_file(cpu, "BlitzCoop.sav", conquest.profile, sizeof conquest.profile, 0);
    conquest.icon_size = dro_file(cpu, "SaveImage.xbx", conquest.icon, sizeof conquest.icon, 0);
    if (!conquest.profile_size || (n && !mp_save_seed(setup, n)))
        port_log("deathrow: cannot initialize shared Conquest saves\n");
    mp_save_register(&dro_policy, NULL);
    port_log("deathrow: profile %u bytes, %u campaigns\n", conquest.profile_size, rd32(0x5638dc));
}
