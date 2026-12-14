/* CE compiler helpers and CRT math share the SH-4 floating-point ABI.
 * DRn has its most significant word in FRn, unlike the in-memory order. */
#ifndef DC_CE_MATH_H
#define DC_CE_MATH_H
/* Match port_libm.c without pulling in MSVC's inline float wrappers. */
double sin(double x);
double cos(double x);
float sqrtf(float x);

static double ce_double(const float *pair)
{
    u32 words[2];
    double d;
    memcpy(&words[1], pair, 4);
    memcpy(&words[0], pair + 1, 4);
    memcpy(&d, words, sizeof d);
    return d;
}

static int ce_math(const char *name, const PortTcArgs *args, u32 *result)
{
    const float *fr = args->fr;
    double d;
    *result = args->rlo[0];
    if (!strcmp(name, "ord_2031")) d = fr[0]; /* __stod */
    else if (!strcmp(name, "ord_2027")) d = (s32)args->r[0];
    else if (!strcmp(name, "ord_1058")) d = sin(ce_double(fr));
    else if (!strcmp(name, "ord_1004")) d = cos(ce_double(fr));
    else if (!strcmp(name, "ord_2025")) d = -ce_double(fr);
    else if (!strcmp(name, "ord_2003")) d = ce_double(fr) / ce_double(fr + 2);
    else if (!strcmp(name, "ord_2007")) d = ce_double(fr) + ce_double(fr + 2);
    else if (!strcmp(name, "ord_2009")) d = ce_double(fr) - ce_double(fr + 2);
    else if (!strcmp(name, "ord_2023")) d = ce_double(fr) * ce_double(fr + 2);
    else {
        if (!strcmp(name, "ord_2034")) port_tx_set_fr0((float)ce_double(fr));
        else if (!strcmp(name, "ord_2030")) port_tx_set_fr0((float)args->r[0]);
        else if (!strcmp(name, "ord_2028")) port_tx_set_fr0((float)(s32)args->r[0]);
        else if (!strcmp(name, "ord_2024")) port_tx_set_fr0(fr[0] * fr[1]);
        else if (!strcmp(name, "ord_2008")) port_tx_set_fr0(fr[0] + fr[1]);
        else if (!strcmp(name, "ord_2026")) port_tx_set_fr0(-fr[0]);
        else if (!strcmp(name, "ord_2022")) *result = fr[0] < fr[1]; /* __lts */
        else if (!strcmp(name, "ord_1021")) port_tx_set_fr0(sqrtf(fr[0]));
        else if (!strcmp(name, "ord_2032") && fr[0] >= 0 && fr[0] < 4294967296.0f)
            *result = (u32)fr[0];
        else if (!strcmp(name, "ord_2033") || !strcmp(name, "ord_2036")) {
            d = !strcmp(name, "ord_2033") ? fr[0] : ce_double(fr);
            if (!(d >= -2147483648.0 && d < 2147483648.0)) return 0;
            *result = (u32)(s32)d;
        } else return 0;
        return 1;
    }
    u32 words[2];
    memcpy(words, &d, sizeof d);
    port_sh4_fr[0] = words[1];
    port_sh4_fr[1] = words[0];
    return 1;
}
#endif
