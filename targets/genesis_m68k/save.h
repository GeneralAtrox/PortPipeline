/* Odd-byte cartridge RAM. Headless runs are volatile unless explicitly opted in. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static u8 save_ram[65536];
static u32 first, last, count;
static char save_path[MAX_PATH], temp_path[MAX_PATH];
static int dirty, split_serial;
static unsigned save_control;
#include "../../port/base/save_trace.h"
#include "eeprom.h"

static u32 header_long(int i)
{
    return (u32)rom[i]<<24 | rom[i+1]<<16 | rom[i+2]<<8 | rom[i+3];
}

static int open_save(u32 hash)
{
    if (memcmp(rom+0x1b0, "RA", 2)) return 1;
    first = header_long(0x1b4);
    last = header_long(0x1b8);
    int e840 = rom[0x1b2] == 0xe8 && rom[0x1b3] == 0x40;
    split_serial = e840 && !(first & 1) && last == first + 1;
    if (split_serial) first = last; /* D8 clock, D0 data */
    if (first < length && (first < 0x200000 || (!split_serial &&
        (rom[0x1b2] != 0xf8 || rom[0x1b3] != 0x20)))) return 0;
    if (!(first & last & 1) || last < first ||
        last >= 0x400000 || (last-first)/2 >= sizeof save_ram) return 0;
    count = (last-first)/2+1;
    serial_save = count == 1 && e840;
    if (serial_save) count = split_serial ? 8192 : 128;
    /* Overlapping SRAM powers up hidden behind ROM. */
    save_control = first >= length || serial_save;
    memset(save_ram, 255, count);
    const char *dir = getenv("GENESIS_SAVE_DIR");
#ifdef GEN_HOST
    if (genesis_temporary_save()) return 1;
    if (!dir) dir = genesis_save_dir();
    if (!dir) return 1;
#elif defined(PLAY)
    if (!dir) dir = ".";
#else
    if (!dir) return 1;
#endif
    if (!*dir || snprintf(save_path, MAX_PATH, "%s/genesis-%08x-%02x.%s", dir, hash, io[1],
                          serial_save ? "eep" : "sav") >= MAX_PATH ||
        snprintf(temp_path, MAX_PATH, "%s.%lu.tmp", save_path, GetCurrentProcessId()) >= MAX_PATH) return 0;
    FILE *f = fopen(save_path, "rb");
    if (!f) return errno == ENOENT && GetFileAttributesA(dir) != INVALID_FILE_ATTRIBUTES;
    int ok = fread(save_ram, 1, count, f) == count && fgetc(f) == EOF && !ferror(f);
    fclose(f);
    return ok;
}

static int flush_save(void)
{
    if (!dirty || !save_path[0]) return 1;
    FILE *f = fopen(temp_path, "wbx");
    if (!f) return 0;
    int ok = fwrite(save_ram, 1, count, f) == count;
    if (fclose(f) || !ok || !MoveFileExA(temp_path, save_path,
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileA(temp_path);
        return 0;
    }
    dirty = 0;
    return 1;
}
