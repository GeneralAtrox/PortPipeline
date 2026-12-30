/* gen_host.c's picture as a 24-bit bitmap file, bottom row first. */
int console_capture_bmp(const char *path)
{
    BITMAPFILEHEADER file = {0};
    BITMAPINFOHEADER info = {0};
    u8 row[GEN_MAX_W * 3] = {0};
    unsigned pitch = (width * 3 + 3) & ~3u;
    if (!width) return 0;
    FILE *out = port_fopen(path, "wb");
    if (!out) return 0;
    file.bfType = 0x4d42;
    file.bfOffBits = sizeof file + sizeof info;
    file.bfSize = file.bfOffBits + pitch * height;
    info.biSize = sizeof info;
    info.biWidth = width;
    info.biHeight = height;
    info.biPlanes = 1;
    info.biBitCount = 24;
    int ok = fwrite(&file, sizeof file, 1, out) && fwrite(&info, sizeof info, 1, out);
    for (unsigned y = height; ok && y; --y) {
        for (unsigned x = 0; x < width; ++x)
            memcpy(row + 3*x, &picture[(y-1)*width+x], 3);
        ok = fwrite(row, pitch, 1, out) == 1;
    }
    return fclose(out) == 0 && ok;
}
