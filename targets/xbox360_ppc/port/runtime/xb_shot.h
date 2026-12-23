/* xb_main.c's picture series (one translation unit with it; here for the 400-line cap) */
static void shot_frame(u32 frame)
{
    /* XB_SHOT_AT=from:to:step saves a picture series in XB_SHOT_DIR. */
    static int set = -1;
    static unsigned long from, to, step;
    if (set < 0) set = getenv("XB_SHOT_DIR") && getenv("XB_SHOT_AT") && sscanf_s(getenv("XB_SHOT_AT"), "%lu:%lu:%lu", &from, &to, &step) == 3 && step;
    if (set > 0 && frame >= from && frame <= to && !((frame - from) % step)) {
        char path[400];
        port_create_directory(getenv("XB_SHOT_DIR"), NULL);
        sprintf_s(path, sizeof path, "%s\\shot_%05u.bmp", getenv("XB_SHOT_DIR"), frame);
        console_capture_bmp(path);
    }
}
