/* The console interface: everything the base needs from the machine a kit emulates or replaces, and nothing else.
 * The kit defines these (one console per executable, so they are plain link-time symbols: no table, no cost in the
 * per-frame path beyond the call itself). A new console fills in this file's declarations in its own console_*.c;
 * tools/game_setup.py scaffolds one with every function stubbed (README.md "Adding a console").
 *
 *   identity      port_console
 *   run state     port_vblank_count
 *   scene dump    console_guest_ptr, console_scene_extra, console_replay_args, console_capture_bmp
 *   menu          console_menu_extra
 *   input         console_pads_changed, console_actions
 *   presenter     console_present_option, console_present_over, console_present_release, console_widens
 *   start-up      port_main, port_setup, port_verify_assets, port_find_image, console_check_image
 */
#ifndef PORT_CONSOLE_H
#define PORT_CONSOLE_H

#include <stddef.h>
#include "base.h"
#include "audio_out.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct PortConsole {
    const char *id;        /* "dreamcast", "saturn": the settings and log use it */
    const char *name;      /* "Dreamcast": the scene-dump prompt names it */
    const char *game;      /* the game's name (the window title, the prompt) */
    const char *version;   /* the build's identity line (--version) */
    unsigned native_w, native_h; /* the console's picture: the window opens as a whole multiple of it */
    unsigned tick_hz;      /* native simulation rate. Use port_sim_hz() for the selected clock. */
    unsigned flags;        /* PORT_CONSOLE_*: what its presenter does (the menu greys an entry the console cannot apply) */
    unsigned replay_fps;   /* the fewest frames a second a headless replay runs at on the slowest machine, for its time limit (--seconds); 0: 150 */
    const char *no_replay; /* why its fixed-clock replay does not reach a dump's frame yet, or NULL: its dumps then replay on the real clock and say so */
    const u8 *native_c_digest; /* optional 32 bytes from native_c_manifest.digest(), NULL when compiled out */
    const unsigned *(*sim_rates)(void); /* optional: --sim-hz choices, native first and 0 last. NULL: every shared rate */
} PortConsole; /* a console that leaves out the last members gets 0 / NULL: the defaults */
enum {
    PORT_CONSOLE_FPSCAP = 2, /* a frame-rate cap (Display > Frame-rate cap) */
    PORT_CONSOLE_ONLINE = 4, /* online play: the Online menu (base/host_online.cpp) and the option --net on|off|HOST[:PORT] */
    PORT_CONSOLE_FCAP = 8,   /* a scene dump also records the next frame draw by draw (base/frame_capture.h; the kit writes the
                                records). Without it nothing is armed, allocated or written: one test a frame */
    PORT_CONSOLE_SPEED = 16, /* fast forward (base/speed.c): the console runs its clock port_speed() times as fast (Game > Fast forward) */
    PORT_CONSOLE_STATE_REPLAY = 32, /* a save state is the session recording from boot, replayed on load (a Dreamcast's,
                                       runtime/dc_state.c): a scene dump's state command takes the replay's time and says so */
    PORT_CONSOLE_STEP_SAFE = 64,   /* a presented frame is a state safe point, so --step-ipc may save and load there
                                      (base/qa_step.c): the N64 and Mega Drive kits only */
    PORT_CONSOLE_STEP_LITE = 128,  /* --step-ipc may step, read and take pictures (no state load or checkpoint), as on a
                                      STATE_REPLAY console, on one that keeps its own save states */
    PORT_CONSOLE_STEP_REAL_CLOCK = 256, /* that stepping runs without --fixed-clock: the kit's fixed clock does not give a run */
};

extern const PortConsole port_console;

/* Parsed once before port_main. Zero inherits the kit default. The kit owns its
 * simulation loop and may reject a rate it cannot run. Keep standalone tools
 * that link only the clock, state codec or netplay independent of host_main. */
typedef struct PortRates { unsigned sim_hz, present_hz; } PortRates;
#ifdef _MSC_VER
__declspec(selectany) PortRates port_rates = {0, 0};
#else
__attribute__((weak)) PortRates port_rates = {0, 0};
#endif
static inline unsigned port_sim_hz(void)
{
    return port_rates.sim_hz ? port_rates.sim_hz : port_console.tick_hz;
}

/* ---- run state ---- */
u32 port_vblank_count(void);   /* ticks the game has run (vertical blanks waited for) */

/* ---- the scene dump ---- */
/* The host address of size bytes at the game's address addr (a scene field's address), or NULL if they are not all in
 * the game's memory. Read only. */
const u8 *console_guest_ptr(u32 addr, u32 size);
/* Console state the dump should name: members appended to the "scene" object, each
 * starting with ",\n    " (see scene_dump.c). May add nothing. */
struct Json;
/* Optional, installed once at start. Fill mixer counters and append additional
 * telemetry members (e.g. ,\"xma\":{...}) with json_* into the supplied buffer. */
typedef struct ConsoleTelemetry {
    u64 draws_frame, draws_total, underruns, clipped_samples;
    double downmix_peak;
} ConsoleTelemetry;
extern void (*console_telemetry)(ConsoleTelemetry *stats, struct Json *extra);

/* Optional RAM provider for machines without in-place save states. Called on
 * the game thread at scene_dump_poll. Tokens belong to the provider until
 * release. A failed restore leaves the machine unchanged. safe() may be NULL.
 * Return false across e.g. persistent writes to invalidate older checkpoints. */
struct RewindUsage;
typedef struct ConsoleRewindOps {
    int (*safe)(void);
    void *(*capture)(u32 vblank);
    int (*restore)(void *token);
    void (*release)(void *token);
    /* Alternative for kits that already own a delta ring and its SessionCursors.
     * Queue a step within the selected duration on their own safe-point thread. Return 0 if unavailable.
     * Such kits leave capture, restore and release NULL, and on success call
     * frame_diag_truncate(restored_vblank) with their session_truncate. */
    int (*step_back)(int seconds);
    /* Resolve a scrub selection to a retained frame, optionally queue it.
     * Some providers count rendered frames separately from guest time. */
    u32 (*seek)(u32 vb, int queue);
    u64 (*clock_ms)(void);
    /* Optional measured costs including provider-owned RAM and GPU copies. */
    void (*usage)(struct RewindUsage *usage, unsigned seconds);
    void (*discard)(void); /* release a provider-owned ring on disable */
} ConsoleRewindOps;
extern const ConsoleRewindOps *console_rewind_ops;
/* Optional: rebuilding any frame of the history for the Scrubber, without changing the history or the live game
 * (rewind_preview.h has the sequence). Called while the game is parked at the console's safe place. */
typedef struct ConsoleScrubOps {
    int (*preview_begin)(void);               /* save the live machine; 0 if it cannot be */
    int (*preview_seek)(u64 target_vblank);   /* restore a checkpoint at least REWIND_PREVIEW_LEAD blanks before it; 0: none */
    void (*preview_end)(int commit);          /* restore the live machine; commit: a rewind to a checkpoint follows */
    u64 (*preview_bounds)(u64 *oldest_vb, u64 *newest_vb); /* the usable checkpoints: how many, the first one's blank and the live one */
} ConsoleScrubOps;
extern const ConsoleScrubOps *console_scrub_ops; /* NULL: older frames keep their thumbnails */
void console_scene_extra(struct Json *j);
/* Arguments the replay command needs beyond the base's (the disc, --vmu, ...): each starts with a space; after is 0
 * before "--replay" and 1 after "--warp" (scene_carry copies this run's option). */
void console_replay_args(struct Json *j, int after);
/* The frame as drawn, to a file (24-bit BMP); 0 on failure. */
int console_capture_bmp(const char *path);
/* The frame as drawn, sampled to w x h top-down RGB8 in memory (--step-ipc shot_rgb); 0 if it cannot. Optional: a kit
 * without one is served from console_capture_bmp's file (qa_step.c). */
int console_capture_rgb(u8 *rgb, u32 w, u32 h);

/* How the frame is being shown (the dump's "output", "window" and "present" members, the play summary's size). */
typedef struct PortView {
    unsigned out_w, out_h;     /* the output's pixel size */
    unsigned frame_w, frame_h; /* the console's frame before scaling */
    int headless;              /* no window */
    int warp;                  /* --warp: a faster than real time run (the replay command repeats it) */
    float presented_fps;       /* frames shown a second, measured */
} PortView;
void console_view(PortView *v);
/* --watch ADDR: log writes to a game word from tick; word 0 stops. A console without a watch does nothing. */
void console_watch(u32 word, u32 tick);
/* --poke-ram ADDR=V: write the byte V to the game's address ADDR (a test's way to a late scene, such as a stage it would
 * take a whole playthrough to reach); 0 if ADDR is not in the game's memory or the console has no poke. */
int console_poke(u32 addr, u8 value);

/* ---- the answer-key emulator (tools/lockstep.py) ----
 * A console that checks its port against an emulator frame by frame hands the emulator's pad, timer and clock values
 * to a recording here. 1: the emulator's frame gave it; 0: use the live one. A console without one returns 0 / live. */
int console_lockstep_pad(HostPad *pad);
s32 console_lockstep_timer(s32 live);
int console_lockstep_time(HostTime *t);

/* ---- the menu bar ---- */
/* A console-only entry: a check (on/off), a choice (one of a set), a command or a submenu of commands, at the end of the named menu ("Display", "Audio",
 * "Input" or "Game"), after a separator. The base builds every other entry, so the menus, their order, names and shortcuts
 * are the same on every console. The setting is the key in the settings file (a check saves on/off, a choice its
 * values[] word); get/set give and take the value; available() greys the entry when the game cannot apply it.
 * A command (Cheats > Unlock everything) calls set(0) when chosen; a submenu (Level select > Title) lists choices[] (at
 * most PORT_MENU_CHOICES_MAX) and calls set(index) for the one chosen. Neither keeps anything in the settings: setting,
 * get and values may be NULL. */
typedef struct PortMenuItem {
    const char *menu;            /* "Display", "Audio", "Input" or "Game" (the base's own: "File") */
    const char *label;           /* with & for the mnemonic */
    int kind;                    /* PORT_MENU_CHECK, PORT_MENU_CHOICE, PORT_MENU_COMMAND or PORT_MENU_SUBMENU */
    const char *setting;         /* the settings.txt key */
    int (*get)(void);            /* check: 0/1; choice: the index */
    void (*set)(int value);
    const char *const *choices;  /* choice: the labels */
    const char *const *values;   /* choice: the settings file's word for each (what the --option takes) */
    unsigned n_choices;
    int (*available)(void);      /* NULL: always; else 0 greys the item */
    int tag;                     /* 0: set is called, as above. Else the game's own command (game.json menu_commands, or a
                                    native game's): a pick goes to the game as (tag, index) at its next tick
                                    (native_game.h pg_native_menu_take) and is recorded; set may be NULL. A tagged
                                    SUBMENU's choices may be more than PORT_MENU_CHOICES_MAX (shown as "1-16", "17-32",
                                    ...), a '>' in one is a path of nested popups, and choices NULL is a runtime list
                                    (pg_native_menu_list); --menu-pick takes the whole path */
} PortMenuItem;
enum { PORT_MENU_CHECK = 1, PORT_MENU_CHOICE = 2, PORT_MENU_COMMAND = 3, PORT_MENU_SUBMENU = 4 };
#define PORT_MENU_CHOICES_MAX 16u /* a choice's or a submenu's entries */
/* The console's entries (a static array), or NULL/0. */
const PortMenuItem *console_menu_extra(unsigned *count);
/* A game's own entries (game.json game_menu: the game defines it), the same kind, after the console's in each menu.
 * Its settings are the game's: a key starting "game." is not a command-line option, so the game reads it itself. */
const PortMenuItem *game_menu_extra(unsigned *count);

/* ---- per-game options (base/game_options.c has the rules) ----
 * A game declares its options in one table, `const PortOptions port_game_options = {items, n};` in its own code (a
 * console kit port_console_options); the base gives each its menu entry, settings key, --ID flag, recording note and
 * value. Adding one is a line in the table and a port_option("id") where the game reads it. */
typedef struct PortOption {
    const char *id;              /* the settings key, the flag (--ID), and the recording's note ("*ID") */
    const char *menu;            /* "Display", "Audio", "Input" or "Game" */
    const char *label;           /* with & for the mnemonic; a noted option says "(from the next start)" */
    int kind;                    /* PORT_MENU_CHECK (0 off, 1 on) or PORT_MENU_CHOICE */
    const char *const *choices;  /* a choice's labels */
    const char *const *values;   /* and its words (the settings file's and the flag's) */
    unsigned n;                  /* a choice's count */
    unsigned dflt;               /* the value in a play run: an improvement is on (1) by default */
    unsigned original;           /* the value that is the original game exactly: checks, scripted and --det runs */
    unsigned flags;              /* PORT_OPTION_NOTE: fixed at start and kept in the recording; else live, never recorded */
    int (*available)(void);      /* NULL: always; else 0 greys the entry */
} PortOption;
typedef struct PortOptions {
    const PortOption *items;
    unsigned n;
} PortOptions;
enum { PORT_OPTION_NOTE = 1 };
/* With PORT_OPTION_NOTE: a menu change applies at the game's next pad read, not the next start, and is recorded there as a
 * menu event (session_events.c) so a replay changes it at the same read. For an option a feature reads each time (not once
 * at start). A define, so a game can ask #ifdef on an older kit. */
#define PORT_OPTION_AT_ONCE 2u
extern const PortOptions port_game_options, port_console_options; /* the game's and the console's (empty if none) */
int port_options_pick(int tag, int index); /* session_events.c, each pad read's menu picks: 1 if an AT_ONCE option's (applied) */
int port_option(const char *id);       /* this run's value (a check 0/1, a choice its index); -1 if no such option */
int port_option_find(const char *id);  /* its index for port_option_at, or -1 */
int port_option_at(int index);
unsigned port_option_picks(int index); /* the menu's picks of it so far (speed.c: a --game-speed percent holds until one) */
int port_options_option(const char *arg, const char *value); /* --ID WORD (input_option passes it on) */
void port_options_start(int play_run); /* the kit at start: the noted options' values (else at the first port_option) */
const PortMenuItem *port_options_menu(unsigned *count); /* their menu entries (host_menu_extra.cpp) */

/* ---- input ---- */
/* The mouse given straight to a game (native_game.h pg_native_mouse_mode, pg_native_mouse). */
enum { PG_MOUSE_LAYOUT, PG_MOUSE_POINTER, PG_MOUSE_LOOK };
typedef struct PgNativeMouse {
    f32 dx, dy, x, y;
    u32 buttons, pressed;
    s32 wheel;
    u8 captured;
} PgNativeMouse;
/* The pointer's picture while the game has the mouse (PG_MOUSE_POINTER; host_mouse.cpp). Any thread may call these; the
 * window takes them at its next poll. pg_native_cursor_image: the game's own pointer art (copied), w x h dots of
 * 0xAARRGGBB (A 0 clear, else opaque), the hotspot (hx, hy) a dot of it, dot: one art dot's width in the 640x480 screen
 * (2 for a 320-dot picture). The window draws it nearest neighbour, a whole number of its pixels a dot (the nearest to the
 * picture's scale, at least 1), again when the window's size or shape changes. pg_native_cursor: what shows while the game
 * has the mouse: PG_CURSOR_SYSTEM (the system's arrow, the default), PG_CURSOR_HAND (its pointing hand), PG_CURSOR_IMAGE
 * (the game's art; the hand until it has given one), PG_CURSOR_HIDDEN. While the player has the mouse (focus lost, a menu
 * or the title bar open) the system's arrow shows. Headless: nothing. */
enum { PG_CURSOR_SYSTEM, PG_CURSOR_HAND, PG_CURSOR_IMAGE, PG_CURSOR_HIDDEN };
void pg_native_cursor_image(const u32 *argb, int w, int h, int hx, int hy, f32 dot);
void pg_native_cursor(int which);
/* Where the output (the window, or --size headless) lies in the 640x480 screen: r[0], r[1] its left and top edges, r[2],
 * r[3] its right and bottom (past 640x480 beside a wide frame, below 0 and past it in the bars), r[4] one output pixel in
 * those units: a game's "at the window's edge" (Dragon Force's edge scroll, U134). 0 before the first frame. Not
 * recorded: a replay gives the replaying window's (the scene dump's replay command passes the player's --size). */
int pg_native_view_rect(f32 r[5]);
/* The base reads the host's keyboard and controllers (input.c) into HostPad (base.h), the Dreamcast controller's
 * layout, which the other consoles' pads fit. A console whose game reads another layout maps from HostPad where it
 * hands the pad to the game. */
void console_pads_changed(void); /* the set of controllers changed (scanned again): the console may re-read what it
                                    shows of them (the Dreamcast's pad skins) */
/* The buttons of the console's own pad that the player can assign (Input > Controls), in the order of host_actions'
 * bits. name is also the --input script's name for it; dflt is the host button it takes until the player chooses:
 * A B X Y START UP DOWN LEFT RIGHT LB RB LT RT L3 R3 BACK GUIDE RSUP RSDOWN RSLEFT RSRIGHT (or "none"). The base's
 * settings keep a choice as bind-<name>. A console whose game reads the HostPad itself (the Dreamcast) returns NULL. */
typedef struct PortAction {
    const char *name;
    const char *dflt;
} PortAction;
const PortAction *console_actions(unsigned *count);

/* ---- start-up: the launcher contract (README.md), run by host_main.cpp ---- */
int port_main(int argc, char **argv); /* the console's start-up, given the argument list the host built */
int port_setup(const char *image, const char *work);         /* --setup-only: check, copy to work\assets\disc */
/* A kit whose game is made ready another way than a copy of its .cue or .gdi image: the native kit, whose game extracts
 * what it needs from its disc into data files. --setup-only (image and work) or --verify-assets (assets; image NULL):
 * the exit code, as port_setup's; -1: the kit has none, the disc copy below runs. */
int console_install(const char *image, const char *work, const char *assets);
/* install.c: work\installation.json {"version", "assets"} (assets relative to work), written last; 0, or 1 (logged). */
int port_install_record(const char *work, const char *assets);
int port_verify_assets(const char *assets);                  /* --verify-assets: check the image in assets */
int port_find_image(const char *dir, char *out, size_t cap); /* the disc image (or setup's image.bin) in dir or a folder below */
/* Is image this console's game? 0 yes; 4 missing or unreadable; 5 another game or region (say why with port_log; the
 * base has already checked that the image's listed track files exist). base/install.c does the rest of the contract. */
int console_check_image(const char *image);
int port_install_fail(int code, const char *fmt, ...); /* install.c: prints "error: ..." (stderr and the log) and returns code */

/* ---- the presenter (base/present.h owns the device, the swap chain and the frame target) ---- */
int console_present_option(const char *arg, const char *value); /* the console's own display options; 0 if not ours */
void console_present_over(void *back_buffer); /* an ID3D11Resource: what the console lays over the frame on the window (nothing, for most) */
void console_present_release(void);           /* the device is going away */
int console_widens(void);                     /* 1: a play run's world fills the window unless the player chose a shape */

void extra_set_fps(unsigned fps); /* --fps N, 0 uncapped */
unsigned extra_fps(void);

/* ---- the base's own, for its menu ---- */
void input_set_rumble(int on); /* --rumble */
int input_rumble(void);
int input_device_count(void);         /* input.c: the gamepads and joysticks open now */
const char *input_device_desc(int i); /* one of them: name, VID:PID, kind */

#ifdef __cplusplus
}
#endif

#endif
