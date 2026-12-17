#ifndef MA_MATCH_H
#define MA_MATCH_H

static const u32 ma_match_id[] = {10, 3, 9, 1, 4, 6};
static int ma_match_active(void)
{
    return ma_ui.match && ma_ui.setup.mode < MA_STORY && xbp_net_active();
}

static u32 ma_invoke(XbCpu *c, u32 fn, u32 self, u32 n, const u32 *args)
{
    XbCpu saved = *c;
    c->ecx = self;
    u32 result = xbp_guest_call(c,fn,n,args);
    *c = saved;
    return result;
}

static void ma_setup_match(XbCpu *c, u32 fn, XbpOrigFn orig, void *ctx)
{
    (void)fn; (void)ctx;
    if (!ma_match_active()) { orig(c); return; }
    /* Same sequence as 91B5A..91C9C, with the chosen mode and level.
     * Pass game-owned strings through the retail assignment function. */
    static const char *const prefix[] = {"DES", "TDES", "LMS", "TLMS", "IT", "GRI"};
    u32 m = rd32(0x389830), settings = rd32(0x387d68);
    XbCpu saved = *c;
    c->esp -= 128;
    u32 name = c->esp, rules = name + 64;
    MaSetup *s = &ma_ui.setup;
    sprintf_s((char *)xbp_ram(name, 64), 64, "\\Multiplay\\%s_Colosseum.wdf", prefix[s->mode]);
    ma_invoke(c, 0x14080, settings, 1, &name);
    u32 level = rd32(settings);
    u32 selected[] = {ma_match_id[s->mode], s->mode == MA_GRINDER ? 0u : 20u,
                      s->players + s->bots, 0, s->players + s->bots, 0, 0};
    memcpy(xbp_ram(rules, sizeof selected), selected, sizeof selected);
    u32 ok = ma_invoke(c, 0xce2c0, rd32(settings + 0x124), 1, &level);
    if (ok & 255u) {
        ma_invoke(c, 0x1b18b0, m, 4, (u32[]){level, 0, 0, rules});
        port_log("MA level %.48s type=%u\n", (const char *)xbp_ram(level,48), rd32(m+0x350));
    }
    *c = saved;
    c->esp += 4;
    c->eax = (ok & 255u) ? rd32(0x384198) : 2;
}

static void ma_ready(XbCpu *c, u32 fn, XbpOrigFn orig, void *ctx)
{
    (void)fn; (void)ctx;
    orig(c);
    if (!ma_match_active()) return;
    ma_invoke(c, 0x1ad130, rd32(0x389830), 0, NULL);
}

static void ma_roster(XbCpu *c, u32 fn, void *ctx)
{
    (void)fn; (void)ctx;
    if (!ma_match_active()) return;
    u32 m = c->ecx;
    wr32(0x34e19c, ma_ui.seats);
    for (unsigned i = 0; i < 4; ++i) {
        if (!(ma_ui.seats & (1u << i))) continue;
        if (!rd32(m+0x640+12*i)) {
            ma_invoke(c, 0x13f90, m + 0x640 + 12*i, 2, (u32[]){rd32(m + 0x640), rd32(m + 0x644)});
        }
        wr32(m+0x670+4*i, ma_chassis[ma_ui.setup.mech[i]]);
        wr32(m+0x680+4*i, ma_ui.setup.skin[i]);
    }
}

static void ma_pilot(XbCpu *c, u32 fn, XbpOrigFn orig, void *ctx)
{
    (void)ctx;
    if (!ma_match_active()) { orig(c); return; }
    u32 p = rd32(c->esp+4), m = rd32(c->esp+8), slot = rd32(p+4);
    /* FE0C0 chooses +14 for team colour and +1C for free-for-all.
     * Assign bots alternately even when there is an odd human count. */
    if (ma_team()) wr32(p + 0x14, slot & 1u);
    else if (ma_ui.setup.mode != MA_GRINDER) wr32(p + 0x1c, slot);
    port_log("MA pilot slot=%u faction=%u name=%x local=%u\n",slot,rd32(p+0x14),rd32(p),rd8(p+0x26));
    orig(c);
    if (!rd8(p+0x26)) {
        u32 game = ma_invoke(c,0xcb000,0,0,NULL);
        u32 player = ma_invoke(c,0xd2770,0,2,(u32[]){slot,rd32(game+0x98)});
        u32 mech = player ? ma_invoke(c,0xd2880,player,0,NULL) : 0;
        if (mech) {
            u32 root = rd32(game + 0x98);
            /* D3720 requires the drive flag normally set by MAInput.
             * D2600 routes controls through a camera handle. Keep the
             * player non-local so D2EC0 never allocates a viewport. */
            u32 camera = ma_invoke(c, 0xcb450, game, 5, (u32[]){root, 0x524, 0, 0, 0});
            if (camera) {
                ma_invoke(c, 0x70bc0, camera, 2, (u32[]){player, 1});
                wr8(camera + 0xb9, 0);
                wr32(player + 0xac, rd32(camera + 0x28));
            }
            if (ma_ui.setup.mode == MA_GRINDER) {
                /* Grinder normally assigns every human to faction one. */
                u32 hostile = ma_invoke(c, 0x1032e0, 0, 1, (u32[]){1});
                wr32(player + 0x90, hostile);
                wr32(mech + 0x90, hostile);
            }
            wr8(player + 0xc0, 1);
            wr32(mech+4,rd32(mech+4)&~0x30000u);
            ma_invoke(c,rd32(rd32(m+4)+8),m+4,2,(u32[]){mech,0});
            port_log("MA bot player=%x mech=%x faction=%x\n",player,mech,rd32(mech+0x90));
        }
        return;
    }
    if (slot >= 4 || (ma_ui.seats >> (slot + 1)) || !ma_ui.setup.bots) return;
    XbCpu saved = *c;
    c->esp -= 128;
    u32 bot = c->esp;
    memcpy(xbp_ram(bot,52), xbp_ram(p,52),52);
    wr8(bot+0x26,0);
    wr8(bot+0x2a,0);
    for (unsigned i = 0; i < ma_ui.setup.bots; ++i) {
        u32 n = slot+1+i;
        wr32(bot+4,n);
        wr32(bot+12,n);
        wr32(bot+20,n);
        wr32(bot+28,i & 1u);
        wr32(bot,bot+64);
        swprintf_s((wchar_t *)xbp_ram(bot+64,64),32,L"AI %u",i+1);
        xbp_guest_call(c,fn,2,(u32[]){bot,m});
        c->esp=bot;
    }
    *c=saved;
}
#endif
