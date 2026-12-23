/* Dump-time thumbnail I/O. Reuse a kit's completed live BMP when the
 * asynchronous staging queue hasn't produced the requested frame yet. */
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "frame_diag.h"

int frame_write_bmp(const char *path, const u32 *rgba, u32 w, u32 h)
{
    BITMAPFILEHEADER fh = {0};
    BITMAPINFOHEADER ih = {0};
    if (!rgba || !w || !h || w > 16384u || h > 16384u) return 0;
    u32 pitch = (w*3 + 3) & ~3u;
    u8 *row = calloc(1, pitch);
    FILE *f = row ? port_fopen(path, "wb") : NULL;
    if (!f) {
        free(row);
        return 0;
    }
    fh.bfType = 0x4d42, fh.bfOffBits = sizeof fh + sizeof ih, fh.bfSize = fh.bfOffBits + pitch*h;
    ih.biSize = sizeof ih, ih.biWidth = (LONG)w, ih.biHeight = (LONG)h, ih.biPlanes = 1, ih.biBitCount = 24;
    int ok = fwrite(&fh, sizeof fh, 1, f) && fwrite(&ih, sizeof ih, 1, f);
    for (u32 y = h; ok && y; y--) {
        const u8 *src = (const u8 *)(rgba + (size_t)(y-1)*w);
        for (u32 x = 0; x < w; x++, src += 4)
            row[x*3] = src[2], row[x*3+1] = src[1], row[x*3+2] = src[0];
        ok = fwrite(row, pitch, 1, f) == 1;
    }
    free(row);
    return fclose(f) == 0 && ok;
}

int frame_read_bmp(const char *path, u32 *rgba)
{
    BITMAPFILEHEADER fh;
    BITMAPINFOHEADER ih = {0};
    FILE *f = port_fopen(path, "rb");
    if (!f) return 0;
    int ok = fread(&fh, sizeof fh, 1, f) && fread(&ih, sizeof ih, 1, f) && fh.bfType == 0x4d42 &&
        (ih.biBitCount == 24 || ih.biBitCount == 32) && ih.biWidth > 0 && ih.biWidth <= 32768 &&
        ih.biHeight && ih.biHeight >= -32768 && ih.biHeight <= 32768 && !ih.biCompression;
    if (ok) {
        u32 w = (u32)ih.biWidth, h = (u32)abs(ih.biHeight), b = ih.biBitCount/8, pitch = (w*b+3)&~3u;
        u8 *row = malloc(pitch);
        ok = row != NULL;
        for (u32 y = 0; ok && y < THUMB_H; y++) {
            u32 sy = (2*y+1)*h/(2*THUMB_H);
            if (ih.biHeight > 0) sy = h-1-sy;
            ok = !_fseeki64(f, fh.bfOffBits + (s64)sy*pitch, SEEK_SET) && fread(row, pitch, 1, f) == 1;
            for (u32 x = 0; ok && x < THUMB_W; x++) {
                const u8 *p = row + (2*x+1)*w/(2*THUMB_W)*b;
                rgba[y*THUMB_W+x] = 0xff000000u | (u32)p[0]<<16 | (u32)p[1]<<8 | p[2];
            }
        }
        free(row);
    }
    fclose(f);
    return ok;
}
