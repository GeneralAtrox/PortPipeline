/* Adapted from the local Power Stone 2 pad_buttons.c. The registry
 * supplies replay marks. Per-device assignments stay local offline. */
#define ACTIONS (BUTTON_ACTIONS - 1u)
#define PANELS 4
#define PART_VIBRATION_A 8
#define PART_VIBRATION_B 9
#define PART_SELECTOR 10
#define ROW_DEFAULT 7 /* the panel's cursor on Initialise Settings */
#define STYLE_PLAYSTATION 2 /* pad_style() */
#define TEXT_SLOT_BASE 3900 /* far above what the game's own tables use (Tex_Init has 0x1000) */
#define TEXT_CHARS " >ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789:"
#define TEXT_CHAR_COUNT ((s32)sizeof TEXT_CHARS - 1)
#define SLOT_SOLID (TEXT_SLOT_BASE + TEXT_CHAR_COUNT)
#define TEXT_DESCS (TEXT_CHAR_COUNT + 2) /* the letters, the backing and the end marker */
#define TEXTURE_SIZE ((f32)GLYPH_IMAGE_SIZE)
#define WHITE 0xffff
#define BACKING_PIXEL 0xf111u
#define TEXT_Z 0.5f /* Sprite_Draw takes 1/z: smaller is nearer, and these sit in front of the panel and its button icons */
#define BACKING_Z 0.6f
#define PANEL_X 16.0f /* the first panel's inside, in screen pixels */
#define PANEL_PITCH 154.0f
#define PANEL_WIDTH 146.0f
#define BACKING_Y 92.0f
#define BACKING_HEIGHT 230.0f /* down to the panel's Initialise Settings */
#define TEXT_INDENT 4.0f
#define TEXT_Y 98.0f
#define LINE_PITCH 22.0f
#define HINT_Y 350.0f
#define CHAR_HEIGHT 14.0f
#define CHAR_ADVANCE 7.0f
#define CHAR_SCALE (CHAR_HEIGHT / 24.0f) /* the font's glyphs are 24 high */
#define NAME_CHARS 9
#define ALPHA_SET 1.0f
#define ALPHA_NONE 0.55f
#define SPRITE_FLAGS 5u
#define SPRITE_MODE 0xffffffffu

static const char *const k_action_names[BUTTON_ACTIONS] = {"NOT USED", "ATTACK", "JUMP", "ACTION", "FUSION 1", "FUSION 2", "DROP", "TAUNT"};

static u8 g_shown[PANELS], g_hidden[PANELS][PART_SELECTOR + 1];
static u32 g_held[PANELS];
static int g_text_ready;
static ResTexDesc g_descs[TEXT_DESCS];

/* What the game's own mapping gives this action: its button bits, and in the high half its action flags. */
static u32 action_code(u32 action)
{
    return ((u32)g_buttonActionBits[action] & 0xffffu) | ((u32)(u8)g_buttonActionFlags[action] << 16);
}

static void mapped(u32 addr, void *arg)
{
    (void)addr;
    (void)arg;
    if (np_current()) return;
    s32 fighter = (s32)port_hook_args()->r[0];
    u32 codes[ACTIONS], held, was;
    Fighter *f;
    u16 *word;
    if (fighter < 0 || fighter >= PANELS) return;
    for (u32 i = 0u; i < ACTIONS; i++) codes[i] = action_code(i + 1u);
    held = port_pad_ex_assign_codes(fighter, codes, ACTIONS);
    was = g_held[fighter];
    if (!held && !was) return;
    if (held != was) game_log_line("pad buttons: P%d modern buttons hold action code %x", fighter + 1, held);
    g_held[fighter] = held;
    f = &g_fighters[fighter];
    word = (u16 *)&f->pad.all;
    word[0] = (u16)(word[0] | (u16)held);
    word[1] = (u16)(word[1] | (u16)was);
    word[2] = (u16)(word[2] | (u16)(held & ~was));
    word[3] = (u16)(word[3] | (u16)(was & ~held));
    f->actionFlags = (s8)(f->actionFlags | (s8)((held & ~was) >> 16));
}

/* Made once each time the screen opens, which is also when the page takes what is kept. */
static void text_make(void)
{
    s32 keep_base = g_texSlotBase;
    u16 *keep_buf = g_glyphBuf;
    const u8 *font = Sdk_BiosFontGetAddress();
    if (g_text_ready) return;
    g_text_ready = 1;
    port_pad_page_enter();
    if (!g_glyphBuf) g_glyphBuf = (u16 *)(uintptr_t)(((u32)(uintptr_t)g_glyphBufMem & 0x1fffffe0u) + 0x20u);
    for (s32 i = 0; i < TEXT_DESCS - 1; i++) {
        g_descs[i].width = GLYPH_IMAGE_SIZE;
        g_descs[i].height = GLYPH_IMAGE_SIZE;
        g_descs[i].type = 0x902u;
        g_descs[i].data = g_glyphBuf;
        g_descs[i].remap = 0;
    }
    g_descs[TEXT_DESCS - 1].width = 0xffffu;
    g_descs[TEXT_DESCS - 1].height = 0xffffu;
    g_descs[TEXT_DESCS - 1].type = RES_TEXDESC_END;
    g_descs[TEXT_DESCS - 1].data = (const void *)(uintptr_t)RES_TEXDESC_END;
    g_descs[TEXT_DESCS - 1].remap = (s32)RES_TEXDESC_END;
    Tex_SetSlotBase(TEXT_SLOT_BASE);
    Sprite_LoadTextures(g_descs, NULL);
    Tex_SetSlotBase(0);
    for (s32 i = 0; i < TEXT_CHAR_COUNT; i++)
        if (TextBox_RenderGlyph(font, BIOSFONT_ASCII, TEXT_CHARS[i], WHITE) == 0) Tex_UploadSlot(TEXT_SLOT_BASE + i, g_glyphBuf);
    for (s32 i = 0; i < GLYPH_IMAGE_SIZE * GLYPH_IMAGE_SIZE; i++) g_glyphBuf[i] = (u16)BACKING_PIXEL;
    Tex_UploadSlot(SLOT_SOLID, g_glyphBuf);
    g_glyphBuf = keep_buf;
    Tex_SetSlotBase(keep_base);
}

static void text_release(void)
{
    s32 keep_base = g_texSlotBase;
    if (!g_text_ready) return;
    g_text_ready = 0;
    Tex_SetSlotBase(TEXT_SLOT_BASE);
    Sprite_ReleaseTextures(g_descs, NULL);
    Tex_SetSlotBase(keep_base);
}

static void draw_sprite(s32 slot, f32 x, f32 y, f32 z, f32 scale_x, f32 scale_y, f32 alpha)
{
    SpriteDraw d;
    memset(&d, 0, sizeof d);
    d.sprite = slot;
    d.pos.x = x;
    d.pos.y = y;
    d.pos.z = z;
    d.scaleX = scale_x;
    d.scaleY = scale_y;
    d.u0 = 0.0f;
    d.v0 = 1.0f;
    d.u1 = 1.0f;
    d.v1 = 0.0f;
    *(f32 *)&d.unknown_28[4] = alpha;
    d.mode = SPRITE_MODE;
    d.anchor = SPRITE_FLAGS;
    Sprite_Draw(&d);
}

static void draw_text(f32 x, f32 y, const char *text, f32 alpha)
{
    for (; *text; text++, x += CHAR_ADVANCE)
        for (s32 i = 1; i < TEXT_CHAR_COUNT; i++)
            if (TEXT_CHARS[i] == *text) {
                draw_sprite(TEXT_SLOT_BASE + i, x, y, TEXT_Z, CHAR_SCALE, CHAR_SCALE, alpha);
                break;
            }
}

static void draw_rows(s32 player)
{
    s32 keep_base = g_texSlotBase;
    f32 left = PANEL_X + PANEL_PITCH * (f32)player;
    unsigned cursor = port_pad_page_cursor(player);
    Tex_SetSlotBase(0);
    draw_sprite(SLOT_SOLID, left, BACKING_Y, BACKING_Z, PANEL_WIDTH / TEXTURE_SIZE, BACKING_HEIGHT / TEXTURE_SIZE, ALPHA_SET);
    for (unsigned row = 0u; row < port_pad_page_rows(); row++) {
        int set;
        const char *value = port_pad_page_row_value(player, row, &set), *from = port_pad_page_row_name(player, row);
        f32 y = TEXT_Y + LINE_PITCH * (f32)row, x = left + TEXT_INDENT;
        f32 alpha = set || row == cursor ? ALPHA_SET : ALPHA_NONE;
        char name[NAME_CHARS + 1];
        s32 n = 0;
        while (from[n] && n < NAME_CHARS - 1) {
            name[n] = from[n];
            n++;
        }
        name[n] = 0;
        if (row == cursor) draw_text(x, y, ">", ALPHA_SET);
        draw_text(x + CHAR_ADVANCE, y, name, alpha);
        draw_text(x + CHAR_ADVANCE * (f32)(NAME_CHARS + 1), y, value, alpha);
    }
    Tex_SetSlotBase(keep_base);
}

static void draw_hint(s32 player)
{
    s32 keep_base = g_texSlotBase;
    Tex_SetSlotBase(0);
    draw_text(PANEL_X + PANEL_PITCH * (f32)player + TEXT_INDENT, HINT_Y, pad_style() == STYLE_PLAYSTATION ? "TRIANGLE: MORE BUTTONS" : "Y: MORE BUTTONS", ALPHA_SET);
    Tex_SetSlotBase(keep_base);
}

/* The panel's rows, its vibration items and its cursor make way: the game shows them only through visible, set once. */
static void hide_parts(GameObj *obj, s32 player, int hide)
{
    static const u8 parts[] = {1, 2, 3, 4, 5, 6, PART_VIBRATION_A, PART_VIBRATION_B};
    g_shown[player] = (u8)hide;
    for (u32 i = 0u; i < sizeof parts; i++) {
        ModelPart *part = obj->parts[parts[i]];
        if (hide) {
            g_hidden[player][parts[i]] = (u8)part->visible;
            part->visible = 0;
        } else {
            part->visible = g_hidden[player][parts[i]];
        }
    }
}

static void close_rows(GameObj *obj, s32 player)
{
    if (!g_shown[player]) return;
    if (port_pad_page_showing(player)) port_pad_page_press(player, PORT_PAD_PAGE_BACK);
    hide_parts(obj, player, 0);
}

/* One frame's presses on the page, in the panel's own way of moving (held directions repeat), each kept at once. */
static void rows_input(GameObj *obj, s32 player, u32 press)
{
    s32 ud = Menu_PadStepWrapUD(player, 1, 2), lr = Menu_PadStepWrapLR(player, 1, 2);
    u32 page = 0u;
    if (press & (PAD_Y | PAD_MENU_CANCEL)) {
        port_pad_page_press(player, PORT_PAD_PAGE_BACK);
        close_rows(obj, player);
        Sound_PlaySystemCue(0, MENU_CUE_MOVE_UD);
        return;
    }
    if (ud != 1) page |= ud < 1 ? PORT_PAD_PAGE_UP : PORT_PAD_PAGE_DOWN;
    if (lr != 1) page |= lr < 1 ? PORT_PAD_PAGE_LEFT : PORT_PAD_PAGE_RIGHT;
    if (press & PAD_A) page |= PORT_PAD_PAGE_OK;
    if (page & (PORT_PAD_PAGE_UP | PORT_PAD_PAGE_DOWN)) port_pad_page_press(player, page & (PORT_PAD_PAGE_UP | PORT_PAD_PAGE_DOWN));
    if (page & (PORT_PAD_PAGE_LEFT | PORT_PAD_PAGE_RIGHT | PORT_PAD_PAGE_OK)) {
        port_pad_page_press(player, page & (PORT_PAD_PAGE_LEFT | PORT_PAD_PAGE_RIGHT | PORT_PAD_PAGE_OK));
        if (page & PORT_PAD_PAGE_OK) Sound_PlaySystemCue(0, MENU_CUE_MOVE_LR);
        port_pad_page_keep();
    }
}

static void panel(u32 addr, void *arg)
{
    (void)addr;
    (void)arg;
    if (np_current()) return;
    GameObj *obj = (GameObj *)(uintptr_t)port_hook_args()->r[0];
    static PadState no_pad;
    s32 player = obj->index;
    u32 press;
    int was_open;
    PadState pad;
    if (obj->pair->state > 1) text_release();
    if (player < 0 || player >= PANELS || obj->state != 1 || obj->pair->state > 1 || obj->pair->subState == 0 ||
        obj->subState == 0 || !fn_8c101e84(player)) {
        if (player >= 0 && player < PANELS && obj->state == 1) close_rows(obj, player);
        return;
    }
    port_hook_skip_call();
    text_make();
    press = g_menuPads[player].all.pressed;
    was_open = g_shown[player];
    if (was_open) {
        rows_input(obj, player, press);
    } else if ((press & PAD_Y) && (s16)obj->counter <= ROW_DEFAULT) {
        port_pad_page_open(player);
        hide_parts(obj, player, 1);
        Sound_PlaySystemCue(0, MENU_CUE_MOVE_UD);
        was_open = 1;
    } else if ((s16)obj->counter == ROW_DEFAULT && (press & PAD_MENU_CONFIRM)) {
        port_pad_page_reset(player);
        port_pad_page_keep();
    }
    /* The panel itself sees no press while the rows have them, and its own cursor stays put. */
    pad = g_menuPads[player];
    if (was_open) g_menuPads[player] = no_pad;
    ButtonCfg_UpdatePanel(obj);
    if (was_open) g_menuPads[player] = pad;
    if (g_shown[player]) {
        obj->parts[PART_SELECTOR]->visible = 0;
        draw_rows(player);
    } else if ((s16)obj->counter <= ROW_DEFAULT) {
        draw_hint(player);
    }
}
