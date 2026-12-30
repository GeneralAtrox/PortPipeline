/* Scanline VDP approximation. Priority order B, A, sprites per priority level. */
static u32 pixels[448][320], palette[192];
#ifdef GEN_HOST
static u32 wide_pixels[448][GEN_MAX_W];
static GenBorderRow borders[224];
static int line_w;
#define LINE_MAX GEN_MAX_W
static u32 *scan_row(unsigned y)
{
    if (gen_border_side) return wide_pixels[y] + gen_border_side;
    return line_w > 320 ? wide_pixels[y] : pixels[y];
}
#else
#define LINE_MAX 320
#define line_w 320
#define scan_row(y) pixels[y]
#endif
static u8 scan[LINE_MAX];

/* Latch R12 at field start, as with the active line count. Interlace 2
   fetches alternate rows of 64-byte patterns on successive fields.
   Keep the opposite field for woven output, even across skipped posts. */
static unsigned double_res;
static unsigned output_height(void) { return 224u << double_res; }
static unsigned field_bit(void) { return double_res & frame; }

/* PAL Mode 5 can display 30 tile rows. The host presents the central
   224 lines, but plane, sprite and window coordinates use the VDP line. */
static unsigned active_lines = 224;

static unsigned display_height(void)
{
    return (io[1] & 64) && (regs[1] & 12) == 12 ? 240u : 224u;
}

static unsigned viewport_row(unsigned y)
{
    unsigned row = y - (active_lines - 224) / 2;
    return (row << double_res) | field_bit();
}

/* Color indices 0..63 are normal, +64 shadow, +128 highlight. */
static void load_color(unsigned i)
{
    unsigned c = cram[2*i]*256u + cram[2*i+1];
    unsigned half = ((c & 14)*9 << 16) | (((c >> 4)&14)*9 << 8) | ((c >> 8)&14)*9;
    palette[i] = half*2;
    palette[i+64] = half;
    palette[i+128] = half + 0x7e7e7e;
}

/* Before active video, remap just the affected entry, preserving the
   already fetched plane and sprite indices. */
static void recolor(unsigned y, unsigned i)
{
#ifdef GEN_HOST
    if (!double_res && !genesis_render()) return;
#endif
    y = viewport_row(y);
    if (y >= output_height()) return;
    load_color(i);
    u32 *dst = scan_row(y);
    for (int x=0; x<line_w; x++)
        if ((scan[x]&63u) == i) dst[x] = palette[scan[x]];
}
static u32 word_at(u32 a) { return vram[a & 65535] * 256u + vram[(a+1)&65535]; }

static int pattern_pixel(const u8 *pattern, u32 tile, int x, int y)
{
    if (tile & 2048) x ^= 7;
    if (tile & 4096) y ^= (8 << double_res) - 1;
    u8 b = pattern[y*4 + x/2];
    int index = (x & 1) ? b & 15 : b >> 4;
    return index ? index + ((tile >> 9) & 48) : 0;
}

static int pixel(u32 tile, int x, int y)
{
    return pattern_pixel(vram + ((tile * (32u << double_res)) & 65535), tile, x, y);
}

static void draw_line(int y)
{
#ifdef GEN_HOST
    if (!double_res && !genesis_render()) return;
#endif
    unsigned row = viewport_row(y);
    if (row >= output_height()) return;
#ifdef GEN_HOST
#endif
    for (int i=0; i<64; i++) load_color(i);
    int cell = 8 << double_res;
    int py = (y << double_res) | (int)field_bit();
    int shade = regs[12]&8;
    u8 bright[LINE_MAX] = {0};
    int width = regs[12]&1 ? 320 : 256;
#ifdef GEN_HOST
    int wide = width == 320 && !double_res && !gen_border_side && gen_wide.width > 320;
    if (wide) width = gen_wide.width;
    line_w = width > 320 ? width : 320;
#endif
    u32 *dst = scan_row(row);
#ifdef GEN_HOST
    if (gen_border_side) {
        const u8 *edge = borders[row];
        for (int i = 0; i < gen_border_side; ++i) {
            dst[i-gen_border_side] = palette[regs[1]&64 ? edge[i] : regs[7]&63];
            dst[320+i] = palette[regs[1]&64 ? edge[i+gen_border_side] : regs[7]&63];
        }
    }
#endif
    {
        memset(scan, regs[7]&63, line_w);
        for (int x=0; x<line_w; x++) dst[x] = palette[scan[x]];
        if (!(regs[1]&64)) return;
        for (int priority=0; priority<2; priority++) {
            for (int p=1; p>=0; p--) {
                int base = p ? (regs[4]&7)*8192 : (regs[2]&56)*1024;
                /* VDP register 16 codes 0, 1, 3 select 32, 64, 128 cells.
                 * Keep the reserved code 2 separate from the wide-plane stride. */
                static const int cells[4] = {32, 64, 32, 128};
                int cols = cells[regs[16]&3], rows = cells[(regs[16]>>4)&3];
                int scroll = (regs[11]&3)==3 ? y : (regs[11]&3)==2 ? y&~7 : 0;
                int dx = word_at((regs[13]&63)*1024 + scroll*4 + p*2);
                int shift_x = 0;
#ifdef GEN_HOST
                u32 side = 0;
                if (wide) {
                    shift_x = p ? gen_wide.shift_b : gen_wide.shift_a;
                    if (gen_view.still && scroll >= gen_view.still)
                        dx = word_at((regs[13]&63)*1024 + (gen_view.still-1)*4 + p*2);
                }
#endif
                for (int x=0; x<width; x++) {
                    int col = (x-shift_x) >> 4;
#ifdef GEN_HOST
                    if ((unsigned)col >= 20)
                        col = gen_wide.vsram_wrap[p] ? col & 7 : col < 0 ? 0 : 19;
#endif
                    int i = ((regs[11]&4) ? col*4 : 0) + p*2;
                    int sy = (py + vsram[i]*256 + vsram[i+1]) & (rows*cell-1);
                    int sx = (x-shift_x-dx) & (cols*8-1);
                    u32 tile = word_at(base+2*((sy/cell)*cols+sx/8));
#ifdef GEN_HOST
                    if (wide && (unsigned)(x-shift_x) >= 320 && gen_side_tile) {
                        /* Cache within a tile only. A column boundary can
                           select another vertical scroll mid-tile. */
                        if (!x || x == shift_x+320 || !(sx&7) || !((x-shift_x)&15)) {
                            int wx = x - shift_x - (s16)dx;
                            int wy = py + (s16)(vsram[i]*256 + vsram[i+1]);
                            side = gen_side_tile(p, wx, wy, tile);
                        }
                        tile = side;
                    }
#endif
                    if (!p && ((y < (regs[18]&31)*8) != !!(regs[18]&128) ||
                               (x < (regs[17]&31)*16) != !!(regs[17]&128))) {
                        int win = (regs[3] & (width >= 320 ? 60 : 62))*1024;
                        sx = x;
                        sy = py;
                        tile = word_at(win + 2*((y/8)*(width >= 320 ? 64 : 32)+x/8));
                    }
#ifdef GEN_HOST
                    /* Walk a pattern row once per tile. Stop before any
                       change of scroll column or margin ownership. */
                    if (wide && !shade && !regs[17] && !regs[18]) {
                        int n = 8 - (sx & 7);
                        int column = 16 - ((x-shift_x)&15);
                        if (n > column) n = column;
                        if (x+n > width) n = width-x;
                        if ((tile >> 15) == (u32)priority) {
                            const u8 *art = vram + ((tile*32)&65535);
                            for (int j=0; j<n; ++j) {
                                int color = pattern_pixel(art, tile, (sx&7)+j, sy&7);
                                if (color) scan[x+j] = (u8)color;
                            }
                        }
                        x += n-1;
                        continue;
                    }
#endif
                    if (shade && (tile & 0x8000)) bright[x] = 1;
                    if ((tile>>15) != (u32)priority) continue;
                    int color = pixel(tile, sx&7, sy&(cell-1));
                    if (color) scan[x] = (u8)color;
                }
            }
            if (shade && !priority)
                for (int x=0; x<width; x++)
                    if (!bright[x]) scan[x] += 64;
            int link = 0;
            u8 occupied[LINE_MAX] = {0};
            int sprite_limit = 80;
#ifdef GEN_HOST
            if (gen_border_side) {
                /* Complete pieces omitted from the guest list underneath
                   its sprites, at the same plane priority as the margin. */
                for (int i=0; i<2*GEN_OVERLAP; ++i) {
                    u8 dot = borders[row][GEN_BORDER_END+i];
                    int x = i < GEN_OVERLAP ? i : 320-2*GEN_OVERLAP+i;
                    if (dot && (dot>>7) == priority) scan[x] = dot&63;
                }
            }
            if (wide) sprite_limit += gen_wide.sat_extra_n;
#endif
            for (int k=0; k<sprite_limit; k++) {
                int a = (regs[5] & (width>=320 ? 126 : 127))*512 + link*8;
                int sy = py + 16*cell - (word_at(a) & (double_res ? 1023 : 511));
                int flags = word_at(a+2);
                int left = (word_at(a+6)&511)-128;
                u32 tile = word_at(a+4);
#ifdef GEN_HOST
                if (k >= 80) {
                    const GenWideSprite *s = &gen_wide.sat_extra[k-80];
                    sy = py + 128 - s->y;
                    flags = s->flags;
                    left = s->left;
                    tile = s->tile;
                } else if (wide && gen_wide.sat_valid && link < 80) {
                    left = gen_wide.sat_x[link];
                    if (link < gen_view.hud)
                        left += gen_wide.shift_a*gen_view.cover/24;
                }
#endif
                int w = ((flags>>10)&3)+1, h = ((flags>>8)&3)+1;
                if (sy>=0 && sy<h*cell && tile>>15 == (u32)priority) {
#ifdef GEN_HOST
                    const u8 *art = k >= 80 ? gen_extra_art[k-80] : NULL;
#endif
                    for (int j=0; j<w*8; j++) {
                        int x=left+j;
                        if (x<0 || x>=width || occupied[x]) continue;
#ifdef GEN_HOST
                        if (k >= 80 && (unsigned)(x-gen_wide.shift_a) < 320) continue;
#endif
                        int tx = tile&2048 ? w-1-j/8 : j/8;
                        int ty = tile&4096 ? h-1-sy/cell : sy/cell;
                        int offset = tx*h+ty, color;
#ifdef GEN_HOST
                        if (art) color = pattern_pixel(art + offset*32, tile, j&7, sy&7);
                        else
#endif
                            color = pixel((tile&~2047u) | ((tile+offset)&2047), j&7, sy&(cell-1));
                        if (!color) continue;
                        occupied[x] = 1;
                        if (shade && color == 63) scan[x] = (scan[x]&63) + 64;
                        else if (shade && color == 62)
                            scan[x] = (u8)((scan[x]&63) + (bright[x] ? 128 : 0));
                        else if (shade && !priority && !bright[x] && (color&15) != 14)
                            scan[x] = (u8)(color + 64);
                        else scan[x] = (u8)color;
                    }
                }
                link = flags & 127;
                if (!link && k < 80) k = 79;
            }
        }
    }
    for (int x=0; x<width; x++) dst[x] = palette[scan[x]];
}

#if defined(PLAY) && !defined(GEN_HOST)
static HWND window;
static int keys[256];
static LRESULT CALLBACK events(HWND w, UINT msg, WPARAM key, LPARAM param)
{
    if (msg == WM_DESTROY) PostQuitMessage(0);
    if (msg == WM_KILLFOCUS) memset(keys, 0, sizeof keys);
    if ((msg == WM_KEYDOWN || msg == WM_KEYUP) && key < 256) keys[key] = msg == WM_KEYDOWN;
    return DefWindowProcA(w,msg,key,param);
}
void genesis_attach_session(HWND window);

static int open_window(void)
{
    WNDCLASSA wc = {0};
    wc.lpfnWndProc = events;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "GenesisPreview";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassA(&wc);
    window = CreateWindowA(wc.lpszClassName, "Genesis", WS_OVERLAPPEDWINDOW|WS_VISIBLE,
               CW_USEDEFAULT,CW_USEDEFAULT,976,760,NULL,NULL,wc.hInstance,NULL);
    if (!window) return 0;
    genesis_attach_session(window);
    return 1;
}

static int display(void)
{
    static DWORD deadline;
    if (!deadline) deadline = GetTickCount();
    MSG msg;
    while (PeekMessage(&msg,NULL,0,0,PM_REMOVE)) {
        if (msg.message == WM_QUIT) return 0;
        DispatchMessage(&msg);
    }
    RECT r;
    GetClientRect(window,&r);
    HDC dc = GetDC(window);
    BITMAPINFO info = {0};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = 320;
    info.bmiHeader.biHeight = -(LONG)output_height();
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    int w = min(r.right,r.bottom*4/3), h=w*3/4;
    StretchDIBits(dc,(r.right-w)/2,(r.bottom-h)/2,w,h,0,0,regs[12]&1?320:256,output_height(),
                  pixels,&info,DIB_RGB_COLORS,SRCCOPY);
    ReleaseDC(window,dc);
    deadline += io[1]&64 ? 20 : (frame%3 ? 17 : 16);
    LONG delay = (LONG)(deadline-GetTickCount());
    if (delay>0) Sleep(delay);
    else if (delay < -100) deadline = GetTickCount();
    return 1;
}
#endif
