/* Blue Spheres has its own camera. The centre still goes through draw_line,
   including the two HUD planes, sprite priority, shadow and palette fades.
   Supply only the margins and missing tails of centre-culled sprites. */
#include <math.h>

static int ss_word(int a)
{
    return vram[a&65535]*256 + vram[(a+1)&65535];
}

static int ss_dot(int tile, int x, int y)
{
    int addr = (tile&2047)*32 + (y&7)*4 + ((x&7)>>1);
    int dot = (vram[addr] >> ((x&1) ? 0 : 4)) & 15;
    return dot ? dot + ((tile>>9)&48) : 0;
}

static int ss_sky(int x, int y)
{
    int tile = ss_word(0xe000 + ((y&248)<<4) + ((x&504)>>2));
    int color = ss_dot(tile, x ^ (tile&2048 ? 7 : 0), y ^ (tile&4096 ? 7 : 0));
    return color ? color : regs[7]&63;
}

/* Solve the inverse perspective of the checker map. In grid units (u,v),
   the projected horizontal coordinate is 104.327*u/z, with
   z = 1 + B*v + C*(u*u+v*v). The vertical coordinate has the same
   denominator. Coefficients fitted to the cartridge's quarter-cell colour
   boundaries. A negative discriminant lies above the curved horizon. */
static void ss_floor(GenBorderRow *rows, int side, int phase, double cs, double sn,
                     int dx, int dy)
{
    const double b = .278603, c = .01309516;
    const double g = 174.29319, h = -43.6647, i = 5.06472;
    const double j = (i-g*c)/(h*c-i*b), q = 1+b*j+c*j*j;
    for (int y=0; y<224; ++y) {
        memset(rows[y]+GEN_BORDER_END, 0, 2*GEN_OVERLAP);
        double k = ((y+.5)*c-i)/(h*c-i*b);
        double t = 1-b*k-2*c*j*k;
        for (int x=0; x<side; ++x) {
            double ray = (160.5+x)/104.32715;
            double det = t*t - 4*c*(ray*ray+k*k)*q;
            if (det < 0) {
                rows[y][side-1-x] = (u8)ss_sky(-1-x-dx, y+dy);
                rows[y][side+x] = (u8)ss_sky(320+x-dx, y+dy);
                continue;
            }
            double z = 2*q/(t+sqrt(det));
            double u = ray*z, v = j+k*z-.125;
            for (int sign=-1; sign<=1; sign+=2) {
                int index;
                if (phase < 16) {
                    /* Two patterns alternate under the cycling CRAM ramp. */
                    index = 4*(int)floor(sign*u) + (int)floor(-4*v - .5*(phase&1));
                } else {
                    int a = (int)floor(sign*u*cs-v*sn);
                    int d = (int)floor(sign*u*sn+v*cs);
                    index = 7-4*((a+d)&1);
                }
                rows[y][sign<0 ? side-1-x : side+x] = (u8)(56+(index&7));
            }
        }
    }
}

/* Decode the live mapping record for each cell, including animated rings.
   Never redraw a piece already present in the retail viewport. */
static void ss_piece(GenBorderRow *rows, int side, int x, int y, int size, int tile, int culled)
{
    int w = 8*(1+((size>>2)&3)), h = 8*(1+(size&3));
    for (int i=0; i<w; ++i) {
        int px = x+i;
        if (px < -side || px >= 320+side) continue;
        int col = px < 0 ? side+px : side+px-320;
        if ((unsigned)px < 320) {
            if (!culled || (px >= GEN_OVERLAP && px < 320-GEN_OVERLAP)) continue;
            col = GEN_BORDER_END + (px < GEN_OVERLAP ? px : px-320+2*GEN_OVERLAP);
        }
        int tx = tile&2048 ? w-1-i : i;
        for (int j=0; j<h; ++j) {
            if ((unsigned)(y+j) >= 224) continue;
            int ty = tile&4096 ? h-1-j : j;
            int off = (tx/8)*(h/8) + ty/8;
            int color = ss_dot(tile+off, tx, ty);
            if (!color) continue;
            if (col >= GEN_BORDER_END)
                rows[y+j][col] = (u8)(color | ((tile>>8)&128));
            else if ((tile&0x8000) || rows[y+j][col] < 56)
                rows[y+j][col] = (u8)color;
        }
    }
}

static void ss_object(GenBorderRow *rows, int side, int type, int depth, int x, int y, int culled)
{
    int record = 0x8400 + 8*type;
    u32 map = r32(record);
    int anim = r16(record+6);
    int pose = (anim&0x7fff) + (anim&0x8000 ? 0 : depth/4-6);
    if (map >= 0x200000 || pose >= 128) return;
    map += cart16(map+2*pose);
    int n = cart16(map);
    if (n > 16) return;
    map += 2;
    for (int i=0; i<n && map<=0x1ffffa; ++i, map+=6) {
        int px = x + (s16)cart16(map+4);
        int py = y + (s8)rom[map];
        int fly = r16(0xe44a);
        if (fly) {
            px = 160 + (((px-160)*(256+fly))>>8);
            py -= fly;
        }
        int tile = r16(record+4)+cart16(map+2);
        if (depth >= 84) tile &= 0x7fff;
        ss_piece(rows, side, px, py, rom[map+1], tile, culled && !fly);
    }
}

static void spheres(GenBorderRow *rows, int side, const u8 *vsram)
{
    /* Update_SSMap latches a frame at $E42C. The simulation can already
       be turning towards the next one. Use the last published position
       and the angle in plane B's scroll, as opposed to the next camera. */
    int phase = ram[0xe42c];
    if (phase > 22) phase = 0;
    int dx = ss_word(0xf002);
    double angle = phase < 16 ? 0 : (phase-15)*.196349540849362;
    double sn = sin(angle), cs = cos(angle);
    ss_floor(rows, side, phase, cs, sn, dx, vsram[2]*256+vsram[3]);

    int dir = (dx>>8)&3;
    int swap = dir&1, forward = dir<2 ? -1 : 1;
    int lateral = (dir==0 || dir==3) ? 1 : -1;
    int across = ram[swap ? 0xe436 : 0xe434];
    int along = ram[swap ? 0xe434 : 0xe436];
    if (forward < 0 && (ram[0xe42f]&7)) ++along;
    u32 table = ((u32)cart16(0x9a77e+phase*4)<<16) | cart16(0x9a780+phase*4);
    if (table > 0x200000-1440) return;

    /* $8770 selects a 15 by 16 projection table, stepping through the
       wrapped layout as specified by $8730. Each cell is five degrees on
       the globe. Rotate its horizontal and forward components AFTER
       projecting onto the sphere, including the eighth-cell phase.
       The ROM clears depth outside the screen but retains X and Y.
       The fitted camera below recovers the integer depth of every active
       ROM entry, including turns. Only extrapolate X/Y outside the table. */
    const double step = .08726646259971648;
    struct Ball { int x, y, type, culled, next; } balls[21*20];
    int head[88] = {0}, count = 0;
    double sx[21], cx[21];
    for (int i=0; i<21; ++i) {
        sx[i] = sin((i-10)*step);
        cx[i] = cos((i-10)*step);
    }
    for (int row=10; row>=-9; --row) {
        double pitch = (row - (phase<16 ? (phase&7)*.125 : 0))*step;
        double sy = sin(pitch), cy = cos(pitch);
        int b = (along+row*forward)&31;
        for (int col=10; col>=-10; --col) {
            int a = (across+col*lateral)&31;
            int type = ram[0x8000 + (swap ? a*32+b : b*32+a)];
            if (!type || type > 12) continue;
            int x = 0, y = 0, depth = 0;
            int mirror = phase<16 && col>6;
            int column = mirror ? -col : col;
            int stored = row>=-6 && row<=9 && column>=-8 && column<=6;
            if (stored) {
                u32 at = table + 6*((row+6)*15+column+8);
                depth = cart16(at)&127;
                x = (s16)cart16(at+2)-128;
                y = (s16)cart16(at+4)-128;
                if (mirror) x = 319-x;
                if (!depth && (unsigned)x < 320) continue;
            }
            int culled = !depth;
            if (culled) {
                double u = sx[col+10], v = sy*cx[col+10];
                double ahead = v*cs-u*sn, drop = 1-cy*cx[col+10];
                double z = 27.607 + 91.212*ahead + 91.097*drop;
                if (z < 24 || z >= 88) continue;
                depth = (int)z;
                if (!stored) {
                    x = (int)(288 + 33014*(u*cs+v*sn)/z)-128;
                    y = (int)((4366.93-13135.5*ahead+33565.8*drop)/z);
                }
            }
            if (depth<24 || depth>=88 || x < -side-16 || x >= 336+side ||
                y < -16 || y >= 240 || (x>=16 && x<304 && !r16(0xe44a))) continue;
            balls[count] = (struct Ball){x, y, type, culled, head[depth]};
            head[depth] = ++count;
        }
    }
    /* Depth order differs from layout order on turns. */
    for (int depth=87; depth>=24; --depth) {
        for (int n=head[depth]; n; n=balls[n-1].next) {
            const struct Ball *ball = &balls[n-1];
            ss_object(rows, side, ball->type, depth, ball->x, ball->y, ball->culled);
        }
    }
}
