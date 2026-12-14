/* Use the game's existing screen passes. Leave target binding, camera and
 * cockpit composition with the guest, including the unblurred b6f00 path. */
static void pc_clear_blur(XbCpu *cpu, u32 addr, void *ctx)
{
    (void)addr;
    (void)ctx;
    wr8(cpu->esp + 4, 0);
}

static void pc_clear_tint(XbCpu *cpu, u32 addr, void *ctx)
{
    (void)cpu;
    (void)addr;
    (void)ctx;
    wr32(0x25b490, 0xffffffffu);
}

static int pc_blur_start(void) { return pc_bind(0xb2680, pc_clear_blur, NULL, NULL); }
static int pc_warp_start(void) { return pc_bind(0xb26a0, pc_clear_blur, NULL, NULL); }
static int pc_tint_start(void) { return pc_bind(0xb20a0, NULL, pc_clear_tint, NULL); }

static const PortAddon pc_no_blur = {
    "pc_no_blur", "Disable depth blur", "Use the sharp battle composite", "Display",
    1, 0, NULL, pc_blur_start, NULL, NULL
};
static const PortAddon pc_no_distortion = {
    "pc_no_distortion", "Disable Shinjuku distortion", "Skip the stage zero bump offset when blur is enabled", "Display",
    1, 0, NULL, pc_warp_start, NULL, NULL
};
static const PortAddon pc_no_tint = {
    "pc_no_tint", "Disable stage colour tint", "Use white for screen multiplication", "Display",
    1, 0, NULL, pc_tint_start, NULL, NULL
};
