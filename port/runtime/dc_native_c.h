/* The game's compiled native functions (tools/dc_native_c.py): the table it writes to OUT/native_c/native_c_table.c. A
 * build without them links dc_native_c.c's empty one. */
#ifndef DC_NATIVE_C_H
#define DC_NATIVE_C_H

#define DC_NATIVE_C_CHOICES 7 /* up to six rates and a terminator */

typedef struct {
    unsigned n;                             /* functions in the place of guest ones */
    void (*init)(void);                     /* before the first guest call */
    void (*reset)(void);                    /* after a rewind or a state load */
    unsigned hz;                            /* default ticks a second; 0: --tick-hz not taken */
    unsigned choices[DC_NATIVE_C_CHOICES];  /* what --tick-hz may ask for */
    unsigned char digest[32];
    const unsigned *pcs;
    unsigned native_hz; /* zero inherits hz in older tables */
} DcNativeC;

extern const DcNativeC port_native_c;

int dc_native_c_contains(unsigned addr);
void dc_native_c_start(void);
void dc_native_c_reset(void);

#endif
