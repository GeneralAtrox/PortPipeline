/* File > Restart keeps cartridge saves. Offer a separate power-on with
   blank, volatile cartridge RAM and a way back to the persistent slots. */
static int temporary_save;
int genesis_temporary_save(void) { return temporary_save; }
static int can_restart(void) { return !session_replaying() && !host_fixed_clock(); }
static int save_mode(void) { return temporary_save; }
static void restart_save(int value)
{
    (void)value;
    if (can_restart())
        port_start_again(temporary_save ? "--temporary-save 0" : "--temporary-save 1");
}

const PortMenuItem *console_menu_extra(unsigned *count)
{
    static const PortMenuItem choices[] = {
        {"File", "Restart &without saving (fresh game)", PORT_MENU_COMMAND, NULL,
         save_mode, restart_save, NULL, NULL, 0, can_restart, 0},
        {"File", "Restart with &cartridge saves", PORT_MENU_COMMAND, NULL,
         save_mode, restart_save, NULL, NULL, 0, can_restart, 0}
    };
    *count = 1;
    return &choices[temporary_save];
}
