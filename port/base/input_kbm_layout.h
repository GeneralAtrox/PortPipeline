/* The kit's default keyboard layout and key-name aliases for input_kbm.c (included once, after port_config.h). */
#ifndef PORT_INPUT_KBM_LAYOUT_H
#define PORT_INPUT_KBM_LAYOUT_H
#include <string.h>

#ifndef PORT_ARROWS_STICK
#define PORT_ARROWS_STICK 0
#endif

#if PORT_ARROWS_STICK
#define ARROW_KEYS "UP=LSUP,DOWN=LSDOWN,LEFT=LSLEFT,RIGHT=LSRIGHT,"
#else
#define ARROW_KEYS "UP=UP+LSUP,DOWN=DOWN+LSDOWN,LEFT=LEFT+LSLEFT,RIGHT=RIGHT+LSRIGHT,"
#endif
/* The kit's layout: Z/X/A/S the face buttons, Enter Start, the arrows the d-pad and the stick, I/K/J/L the d-pad,
 * Q or Left Shift the L trigger and W or Space the R trigger, E/R LB/RB, and the numpad 8/2/4/6 the right
 * stick (the camera). */
static const char k_kit_keys[] = "Z=A,X=B,A=X,S=Y,RETURN=START,KP_ENTER=START," ARROW_KEYS
                                 "I=UP,K=DOWN,J=LEFT,L=RIGHT,Q=LT,W=RT,LSHIFT=LT,SPACE=RT,E=LB,R=RB,"
                                 "NUM8=RSUP,NUM2=RSDOWN,NUM4=RSLEFT,NUM6=RSRIGHT";

/* NUM0..NUM9 name the numpad's keys (SDL calls them "Keypad N"); any other name is SDL's own. */
static const char *kbm_key_alias(const char *name)
{
    static const char *const keypad[] = {"Keypad 0", "Keypad 1", "Keypad 2", "Keypad 3", "Keypad 4",
                                         "Keypad 5", "Keypad 6", "Keypad 7", "Keypad 8", "Keypad 9"};
    if ((name[0] == 'N' || name[0] == 'n') && (name[1] == 'U' || name[1] == 'u') && (name[2] == 'M' || name[2] == 'm') &&
        name[3] >= '0' && name[3] <= '9' && !name[4])
        return keypad[name[3] - '0'];
    return name;
}

#endif
