"""Dreamcast pacer and B2 signatures. Nearest existing: core.xmatch.normalize
uses catalog lengths and sees embedded pools as code. Here use the verified
extents, skip pool islands, and include the values of MOVA float literals.
No title PCs, executable bytes or absolute guest pointers in the database.
"""
from hashlib import sha256
import json

# Signature id -> (SDK name, byte extent, half-open non-code ranges).
# The init routine ends with a pool that belongs to its compilation unit.
SHAPES = {
    "kamui_pace": ("kmSetWaitVsyncCount", 10, ()),
    "kamui2_pace": ("kmSetWaitVsyncCount", 26, ()),
    "ninja_frame": ("njWaitVSync", 182, ()),
    "ninja_system": ("njInitSystem", 938, ((110, 178), (350, 370), (546, 606), (834, 938))),
    "kamui_vblank": ("kmiVblankInHandler", 862, ((134, 224), (480, 576))),
    "display_stop": ("kmStopDisplayFrameBuffer", 92, ()),
    "sofdec_quad": ("sofdecMovieQuad", 526, ((336, 364),)),
}


def fingerprint(img, pc, length, gaps):
    """Hash instructions, constants and slot equivalence, in reference order.
    MOV.L/MOV.W pool placement and external BRA/BSR targets can relocate.
    A pointer becoming a constant, splitting a slot or merging two fails.
    """
    end = pc + length
    if not img.in_image(pc, length):
        return None
    stream, slots = [], {}

    def slot(value):
        return slots.setdefault(value, len(slots))

    for at in range(pc, end, 2):
        if any(start <= at - pc < stop for start, stop in gaps):
            continue
        word = img.u16(at)
        top = word >> 12
        if top in (10, 11):
            target = at + 4 + 2 * (((word & 4095) ^ 2048) - 2048)
            if not pc <= target < end:
                stream.append((top << 12, "branch", slot(target)))
                continue
        if top in (9, 13) or word >> 8 == 0xc7:
            size = 2 if top == 9 else 4
            ref = (at & -size) + 4 + size * (word & 255)
            if not img.in_image(ref, size):
                return None
            value = img.u16(ref) if size == 2 else img.u32(ref)
            if top == 13 and value >> 24 in (0x0c, 0x8c, 0xac):
                stream.append((word & 0xff00, "address", slot(value)))
            else:
                stream.append((word & 0xff00, "constant", value))
        else:
            stream.append(word)
    return sha256(json.dumps(stream, separators=(",", ":")).encode()).hexdigest(), list(slots)


DIGESTS = {
    "ninja_system": "e6e0011a58f334653552293f4a30e0dff6cf1882ab010aa1c55eecd944add6d6",
    "ninja_frame": "0a34cc3e12c8994b85f7f3a7b2fd8945259e6bb8a53d6e83cbb3f652f375daa9",
    "kamui_pace": "d216e106db01a9c1282fc778d545b90a10d84a2b32bc617b38f60c6e32b09e97",
    "kamui_vblank": "aa87a28c04eda0b774e9511a046a89d98c0c862d1b5c63f76d0cf8d11bd56e36",
    "kamui2_pace": "ceeec6d9603d0a3cab630b839756d842fa32192d1179a71baa4f540173874279",
    "display_stop": "47d6fa9dec7eacff879f081ae4cb64a5aea93c250e71d8c13724cd5e57d24244",
    "sofdec_quad": "d9508394e2ef491ecf98ab572fbbf90e407a575e756c638a528bb18d57d05e9d",
}

# Relocations in first-reference order. B2 bodies consume DC_SLOT_n.
LABELS = {
    "ninja_system": (
        "AT_NJ_DISPLAY_MODE", "AT_NJ_FRAME_MODE", "AT_NJ_SCREEN",
        "AT_NJ_FRAME_SIZE_W", "AT_NJ_WAITVSYNC_COUNT", "AT_NJ_FRAME_SIZE_H",
        "FN_WAIT_VSYNC", "FN_NJ_SET_VIDEO_MODE", "FN_SY_CBL_CHECK_CABLE",
        "FN_KM_INIT_DEVICE", "AT_NJ_PAL_EXTENSION", "FN_KM_SET_PALEXT_CALLBACK",
        "FN_NJ_PAL_EXT_CALLBACK_FUNC", "FN_KM_SET_DISPLAY_MODE", "AT_NJ_SYSTEM_CONFIGURATION",
        "AT_NJ_FRAME_SURFACES", "AT_NJ_FRAME_SURFACE_0", "AT_NJ_FRAME_SURFACE_1",
        "AT_NJ_VERTEX_BUFFER_WORDS", "AT_NJ_TEXTURE_MEMORY_SIZE", "AT_NJ_VERTEX_BUFFER_DESC",
        "AT_NJ_EOR_CHECK_ENABLED", "AT_NJ_RENDER_BUSY", "AT_NJ_VERTEX_TRANSFER_PENDING",
        "AT_NJ_FATAL_ERROR", "FN_KM_SET_EOR_CALLBACK", "FN_NJ_SET_EOR_FLAG",
        "FN_KM_SET_END_OF_VERTEX_CALLBACK", "FN_NJ_SET_EOV_FLAG", "FN_KM_SET_FATAL_ERROR_CALLBACK",
        "FN_NJ_SET_ERR_FLAG", "FN_KM_SET_WAIT_VSYNC_COUNT", "FN_NJ_INIT_GLOBAL",
        "FN_NJ_SET_BORDER_COLOR", "AT_NJ_BOOT_ROM_RESET",
    ),
    "ninja_frame": (
        "AT_NJ_FLIP_START_TIME", "FN_SY_TMR_GET_COUNT", "AT_NJ_EOR_CHECK_ENABLED",
        "FN_SY_TMR_DIFF_COUNT", "FN_SY_TMR_COUNT_TO_MICRO", "AT_NJ_RENDER_BUSY",
        "FN_NJ_EXE_EOR_FUNCTION", "FN_KM_RENDER", "AT_NJ_VSYNC_COUNT",
        "AT_NJ_DRAW_POLYGON", "AT_NJ_CALC_VERTEX", "AT_NJ_CALC_POLYGON",
        "FN_KM_FLIP_FRAME_BUFFER", "FN_PD_EXEC_PERIPHERAL_SERVER", "AT_NJ_VERTEX_BUFFER_DESC",
        "AT_NJ_FLIP_END_TIME", "AT_NJ_START_VERTEX_OP", "AT_NJ_START_VERTEX_OM",
        "AT_NJ_START_VERTEX_TP", "AT_NJ_START_VERTEX_TM", "AT_NJ_START_VERTEX_PT",
    ),
    "kamui_pace": (
        "KM_VSYNC_RELOAD",
    ),
    "kamui_vblank": (
        "KM_INTERRUPT_EVENTS", "KM_VBLANKS_WAITED", "KM_CONFIGURATION",
        "AT_KM_CURRENT_FIELD", "AT_KM_FIELD_TOGGLE", "KM_DISPLAY_MODE",
        "AT_KM_FLIP_OVERDUE", "KM_VSYNC_COUNTDOWN", "KM_VSYNC_RELOAD",
        "KM_DIRECT_TRANSFER_ACTIVE", "KM_RESET_PENDING", "AT_KM_STATISTICS",
        "KM_FB_W_CTRL", "KM_FB_W_LINESTRIDE", "KM_FB_X_CLIP",
        "KM_FB_Y_CLIP", "KM_RENDER_BUSY", "KM_FRAME_BASE",
        "KM_RENDER_TIMEOUT", "KM_TRANSFER_TIMEOUT", "FN_KMI_DMA_HAZARD_RESET",
        "KM_TRANSFER_BUSY", "KM_FB_R_CTRL", "KM_AUTOSORT_DISABLED",
        "KM_REGION_PASS_FLAGS", "FN_KMI_CREATE_REGION_ARRAY", "KM_REGION_LAYOUT",
        "AT_KM_RENDER_RETRIES", "FN_KMI_FLIP_RENDERED_FRAME", "FN_KMI_START_TRANSFER",
        "FN_KMI_START_RENDER", "KM_FRAME_PENDING",
    ),
    "kamui2_pace": (
        "DC_SLOT_0",
    ),
    "display_stop": (
        "KM_FB_R_CTRL", "FN_KMI_WRITE_REGISTER", "KM_VO_CONTROL",
        "FN_KMI_RESET_INTERRUPT_COUNTERS", "FN_KMI_RESET_TILE_ACCELERATOR",
        "KM_VBLANK_COUNT", "KM_DISPLAY_STOPPED",
    ),
    "sofdec_quad": (),
}
