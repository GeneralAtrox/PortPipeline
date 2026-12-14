/* Native Windows CE startup probe. The layout comes from the same wince_pe
 * loader as the census. Only the game's translated C runs. */
#include <string.h>
#include <windows.h>
#include <bcrypt.h>
#include "port.h"
#include "tx_rt.h"
#include "platform.h"
#include "exit_codes.h"

typedef struct { u32 rva, offset, size; } CeSection;
typedef struct { u32 slot, target; const char *dll, *name; } CeImport;
#include "ce_layout.h"

/* CE services disc and audio workers on the main thread. Urban Chaos
 * reaches 59 ms between mixer ticks during a widescreen tutorial.
 * Request the runtime's four-tick device lead. Guest timing is unchanged. */
const int dc_extended_audio_lead = 1;

u32 tc_call(u32 target, const PortTcArgs *args);
f32 tc_callf(u32 target, const PortTcArgs *args);

static int verify(const u8 *file, u32 size)
{
    static const char *const expected[] = PORT_BOOT_SHA256;
    unsigned char hash[32];
    char hex[65];
    if (size != CE_FILE_SIZE || !BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA256_ALG_HANDLE,
            NULL, 0, (PUCHAR)file, size, hash, sizeof hash))) return 0;
    for (int i = 0; i < 32; i++) sprintf_s(hex + 2 * i, 3, "%02x", hash[i]);
    return !strcmp(hex, expected[0]);
}

static const CeImport *lookup(u32 target)
{
    /* A CE linker can emit a tail jump through an IAT slot instead of
     * loading it at each call site. Resolve only a complete, aligned
     * mov.l @(1,pc),r0 / mov.l @r0,r0 / jmp @r0 / nop veneer, and
     * require the literal and live binding to agree with the PE. */
    static const u16 veneer[] = {0xd001, 0x6002, 0x402b, 0x0009};
    if (!(target & 3u) && target >= PORT_IMAGE_BASE && target + 12u > target &&
        target + 12u <= imports[0].target &&
        !memcmp((const void *)(uintptr_t)target, veneer, sizeof veneer)) {
        u32 slot = *(const u32 *)(uintptr_t)(target + 8u) | GUEST_RAM_BASE;
        for (size_t i = 0; i < _countof(imports); i++) {
            if (slot == imports[i].slot &&
                *(const u32 *)(uintptr_t)slot == imports[i].target - GUEST_RAM_BASE)
                return &imports[i];
        }
    }
    if (target >= imports[0].target && target < PORT_IMAGE_BASE + CE_SIZE) {
        for (size_t i = 0; i < _countof(imports); i++)
            if (target == imports[i].target) return &imports[i];
    }
    if (target < PORT_IMAGE_BASE || target >= imports[0].target) {
        port_log("Windows CE: invalid call %08x\n", target);
        port_exit("outside the executable", PORT_EXIT_FAILED);
    }
    return NULL;
}

static u32 unsupported(const CeImport *imp, const PortTcArgs *args)
{
    port_log("Windows CE: unresolved %s!%s at %08x, r4..r7 %08x %08x %08x %08x\n",
             imp->dll, imp->name, imp->target, args->r[0], args->r[1], args->r[2], args->r[3]);
    port_exit("missing Windows CE service", PORT_EXIT_FAILED);
    return 0;
}

/* Checkpoint the guest-facing CE state alongside RAM and the suspended
 * worker fibers. The scanout cache belongs to the live graphics device. */
#include "dc_rewind_region.h"
#include "crt.h"
#include "draw.h"
#include "input.h"
#include "lcd.h"
#include "sound.h"
#pragma data_seg()
#pragma bss_seg()

static u32 enum_display(const PortTcArgs *args)
{
    const wchar_t driver[] = L"dragon";
    const wchar_t description[] = L"DirectDraw HAL for Dragon platform";
    PortTcArgs cb = {0};
    u32 sp = port_tx_enter(0, 128);
    cb.r[1] = sp;
    cb.r[2] = sp + sizeof description;
    cb.r[3] = args->r[1];
    memcpy(ce_span(cb.r[1], sizeof description), description, sizeof description);
    memcpy(ce_span(cb.r[2], sizeof driver), driver, sizeof driver);
    u32 target = args->r[0] | GUEST_RAM_BASE;
    if (lookup(target)) port_exit("invalid enumeration callback", PORT_EXIT_FAILED);
    port_log("Windows CE: DirectDrawEnumerateW callback %08x\n", target);
    tc_call(target, &cb);
    port_tx_leave(sp, 128);
    return 0; /* DD_OK: the single primary device has been enumerated */
}

static u32 service(const CeImport *imp, const PortTcArgs *args)
{
    if (!strcmp(imp->dll, "COREDLL.DLL")) return core_call(imp, args);
    if (!strcmp(imp->dll, "DSOUND.DLL") && !strcmp(imp->name, "ord_1"))
        return create_sound(imp, args);
    if (!strcmp(imp->dll, "PLATUTIL.DLL")) {
        if (!strcmp(imp->name, "FirmwareGetCountryCode")) return CE_COUNTRY;
        if (!strcmp(imp->name, "GetVideoOutputFormat")) return 0x40; /* VGA */
        if (!strcmp(imp->name, "FirmwareGetSoundMode")) return 0; /* stereo */
        if (!strcmp(imp->name, "FirmwareGetLanguageCode")) {
#ifdef PORT_CONSOLE_LANGUAGE
            return PORT_CONSOLE_LANGUAGE;
#else
            return 1; /* English, as in bios_dc.c */
#endif
        }
    }
    if (!strcmp(imp->dll, "MMTIMER.DLL") && !strcmp(imp->name, "timeGetTime"))
        return (u32)dc_game_ticks(1000);
    if (!strcmp(imp->dll, "DINPUTX.DLL") && !strcmp(imp->name, "DirectInputCreateW"))
        return input_create(imp, args);
    if (!strcmp(imp->dll, "MAPLEDEV.DLL") && !strcmp(imp->name, "MapleEnumerateDevices"))
        return maple_enumerate(args);
    if (!strcmp(imp->dll, "MAPLEDEV.DLL") && !strcmp(imp->name, "MapleCreateDevice"))
        return maple_create(imp, args);
    if (!strcmp(imp->dll, "DDRAW.DLL") && !strcmp(imp->name, "DirectDrawCreate"))
        return create_draw(imp, args);
    if (!strcmp(imp->dll, "DDRAW.DLL") && !strcmp(imp->name, "DirectDrawEnumerateW"))
        return enum_display(args);
    return unsupported(imp, args);
}

u32 ce_call(u32 target, const PortTcArgs *args)
{
    /* Each vtable slot doubles as its dispatch token. Keep the bounds
     * tied to the allocation, including for released COM interfaces. */
    for (u32 i = 0; i < table_count; i++) {
        const CeTable *table = &tables[i];
        u32 offset = target - GUEST_RAM_BASE - table->slots;
        if (!(offset & 3u) && offset / 4u < table->count) {
            /* A nested COM call is observable work to the poll detector,
             * even though it bypasses the translated dispatch table. */
            port_tx_call_seq++;
            u32 result = table->call(offset / 4u, args);
            port_sh4_lo[0] = result;
            return result;
        }
    }
    const CeImport *imp = lookup(target);
    if (!imp) return tc_call(target, args);
    /* Import veneers tail-call the service. Their generated wrappers fetch
     * the return register from scratch state, including void prototypes. */
    u32 result = service(imp, args);
    port_sh4_lo[0] = result;
    return result;
}

f32 ce_callf(u32 target, const PortTcArgs *args)
{
    const CeImport *imp = lookup(target);
    if (!imp) return tc_callf(target, args);
    u32 result;
    if (!strcmp(imp->dll, "COREDLL.DLL") && ce_math(imp->name, args, &result)) {
        port_sh4_lo[0] = result;
        return port_tx_fr_arg(0);
    }
    unsupported(imp, args);
    return 0;
}

void WinCE_Start(void)
{
    u32 size;
    const u8 *file = port_boot_image(&size);
    if (!file || !verify(file, size)) {
        port_exit("Windows CE executable hash mismatch", PORT_EXIT_FAILED);
        return;
    }
    u8 *base = (u8 *)(uintptr_t)PORT_IMAGE_BASE;
    if (memcmp(base, file, size)) {
        port_exit("Windows CE probe requires --thunks off", PORT_EXIT_FAILED);
        return;
    }
    memset(base, 0, CE_SIZE);
    memcpy(base, file, CE_HEADERS);
    for (size_t i = 0; i < _countof(sections); i++) {
        const CeSection *s = sections + i;
        memcpy(base + s->rva, file + s->offset, s->size);
    }
    for (size_t i = 0; i < _countof(imports); i++) {
        const CeImport *imp = imports + i;
        *(u32 *)(uintptr_t)imp->slot = imp->target - GUEST_RAM_BASE;
    }
    /* WinMainCRTStartup(instance, previous instance, empty UTF-16 command, SW_SHOW). */
    PortTcArgs args = {0};
    args.r[0] = PORT_IMAGE_BASE - GUEST_RAM_BASE;
    args.r[2] = (PORT_IMAGE_BASE - GUEST_RAM_BASE + CE_SIZE + 3u) & ~3u;
    args.r[3] = SW_SHOW;
    *(u16 *)(uintptr_t)(GUEST_RAM_BASE + args.r[2]) = 0;
    /* The SH-4 CE runtime uses GBR-relative thread-local storage. */
    u32 tls = local_resize(0, 4096, LMEM_ZEROINIT);
    if (!tls) {
        port_exit("Windows CE TLS allocation failed", PORT_EXIT_FAILED);
        return;
    }
    sh4_ldc_gbr(tls);
    port_log("Windows CE: verified %s, %u imports, translated entry %08x\n",
             PORT_BOOT_FILE, (u32)_countof(imports), CE_ENTRY);
    u32 result = ce_call(CE_ENTRY, &args);
    port_log("Windows CE: process returned %08x\n", result);
    if (result) port_exit("Windows CE process failed", PORT_EXIT_FAILED);
}
