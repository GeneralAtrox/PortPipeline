#ifndef MA_BOTS_H
#define MA_BOTS_H
#include <math.h>
typedef union MaValue { float f; u32 bits; } MaValue;

static float ma_float(u32 at)
{
    MaValue v = {.bits = rd32(at)};
    return v.f;
}

/* 1423B0 builds an input message (192870), sends the bound commands
 * through 192960, then closes each tick with command 31. No XInput port
 * or viewport is allocated for an autonomous pilot. */
static void ma_command(XbCpu *c, u32 event, u32 action, float value)
{
    MaValue v = {.f = value};
    u32 a = event + 0x1c;
    memset(xbp_ram(a, 28), 0, 28);
    wr32(a, action);
    wr32(a + 4, v.bits);
    wr32(a + 16, v.bits);
    ma_invoke(c, 0x192960, event, 0, NULL);
}

static void ma_drive(XbCpu *c, u32 fn, XbpOrigFn orig, void *ctx)
{
    (void)fn; (void)ctx;
    u32 first = rd32(c->esp + 4);
    orig(c);
    if (!ma_match_active() || !ma_ui.setup.bots) return;
    u32 list = rd32(0x387cf4), count = (rd32(0x387cf8) - list) / 4;
    if (!list || count > 8 || !count || rd32(list) != first) return;
    u32 players[8], pos[8] = {0};
    for (u32 i = 0; i < count; ++i) {
        players[i] = rd32(list + i * 4);
        u32 body = ma_invoke(c, 0xd2880, players[i], 0, NULL);
        if (body && rd32(body + 0x88) && rd32(body + 0xa0)) {
            pos[i] = rd32(body + 0xa0) + 0x48;
            if (!rd8(players[i] + 0xc2)) wr32(body + 4, rd32(body + 4) & ~0x30000u);
        }
    }
    XbCpu saved = *c;
    c->esp -= 96;
    u32 event = c->esp;
    double now;
    memcpy(&now, xbp_ram(0x364610, 8), 8);
    /* Same four columns as 181B00. Row zero scales response, row one
     * scales the interval between bursts (107526..107550). */
    u32 tier = 0x389328 + 4 * ma_ui.setup.skill;
    float response = ma_float(tier), interval = ma_float(tier + 16);
    for (u32 i = 0; i < count; ++i) {
        u32 p = players[i];
        if (!pos[i] || rd8(p + 0xc2)) continue;
        float x = ma_float(pos[i]), z = ma_float(pos[i] + 8);
        float best = 1e20f, angle = 0;
        u32 target = count;
        for (u32 j = 0; j < count; ++j) {
            if (j == i || !pos[j] || (ma_team() && rd32(p + 0x90) == rd32(players[j] + 0x90))) continue;
            float dx = ma_float(pos[j]) - x, dz = ma_float(pos[j] + 8) - z;
            float dist = dx*dx + dz*dz;
            if (dist >= best) continue;
            best = dist;
            target = j;
            angle = atan2f(dx, dz) - ma_float(pos[i] + 0x2c) * 0.01745329252f;
        }
        float turn = fmaxf(-1.f, fminf(1.f, atan2f(sinf(angle), cosf(angle)) * response));
        float fire = target < count && fmod(now + i, 0.6 + interval) < 0.6 ? 1.f : 0.f;
        ma_invoke(c, 0x192870, event, 2, (u32[]){p + 0x24, p + 0x24});
        wr32(event + 0x18, i + 1);
        ma_command(c, event, 4, target < count && best > 225.f ? 1.f : 0.f);
        ma_command(c, event, 8, target < count ? 0.4f * sinf((float)now + (float)i) : 0.f);
        ma_command(c, event, 9, turn);
        ma_command(c, event, 0x14, fire);
        ma_command(c, event, 31, 0);
        ma_invoke(c, 0x1928e0, event, 0, NULL);
        if (host_arg("--xbox-net-frames") && xbp_frame_number() % 60 == 0)
            port_log("MA bot %u team=%u pos=%.2f,%.2f yaw=%.3f target=%u turn=%.2f fire=%.0f response=%.2f interval=%.2f\n",
                     i, rd32(p+0x90), x, z, ma_float(pos[i]+0x2c),target,turn,fire,response,interval);
    }
    *c = saved;
}
#endif
