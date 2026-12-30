/* Included for PC24 and PC53 under /fp:strict. T is the x87 working
 * precision. Each (float) marks a guest spill, including the asymmetry
 * between the first six minors and the last six. Keep expression order. */
static void XG_INVERT(const float *in, XgInverse *r, int store_det)
{
    T m[16];
    for (int i = 0; i < 16; ++i) m[i] = (T)in[i];
    T a = (float)(m[5]*m[0] - m[4]*m[1]);
    T b = (float)(m[9]*m[0] - m[8]*m[1]);
    T d = (float)(m[13]*m[0] - m[12]*m[1]);
    T e = (float)(m[9]*m[4] - m[8]*m[5]);
    T f = (float)(m[13]*m[4] - m[12]*m[5]);
    T g = (float)(m[13]*m[8] - m[12]*m[9]);
    float *w = r->frame;
    w[0] = (float)(m[2]*e - m[6]*b + m[10]*a);
    w[1] = (float)(m[6]*d - m[14]*a - m[2]*f);
    w[2] = (float)(m[2]*g - m[10]*d + m[14]*b);
    w[3] = (float)(m[10]*f - m[14]*e - m[6]*g);
    w[4] = (float)(b*m[7] - a*m[11] - e*m[3]);
    w[5] = (float)(f*m[3] - d*m[7] + a*m[15]);
    w[6] = (float)(d*m[11] - b*m[15] - g*m[3]);
    w[10] = (float)(g*m[7] - f*m[11] + e*m[15]);

    a = (float)(m[2]*m[7] - m[6]*m[3]);
    b = (float)(m[2]*m[11] - m[10]*m[3]);
    d = m[2]*m[15] - m[14]*m[3];
    e = m[6]*m[11] - m[10]*m[7];
    f = m[6]*m[15] - m[14]*m[7];
    g = m[10]*m[15] - m[14]*m[11];
    w[17] = (float)(b*m[5] - a*m[9] - e*m[1]);
    w[12] = (float)(f*m[1] - d*m[5] + a*m[13]);
    w[11] = (float)(d*m[9] - b*m[13] - g*m[1]);
    T first = g*m[5] - f*m[9] + e*m[13];
    w[8] = (float)first;
    r->arg = (float)(e*m[0] - b*m[4] + a*m[8]);
    w[20] = (float)(d*m[4] - a*m[12] - f*m[0]);
    w[13] = (float)(m[0]*g - d*m[8] + b*m[12]);
    T second = f*m[8] - e*m[12] - g*m[4];
    w[9] = (float)second;
    w[7] = in[0], w[14] = in[4], w[15] = in[8], w[16] = in[12], w[18] = (float)a;

    T det = w[17]*m[12] + w[12]*m[8] + w[11]*m[4] + w[8]*m[0];
    if (store_det) r->det = (float)det;
    w[19] = (float)((T)1 / det);
    T inv = (T)w[19];
    static const int order[15] = {8,11,12,17, 9,13,20,0, 10,6,5,4, 3,2,1};
    for (int i = 0; i < 15; ++i)
        r->out[i] = (float)(inv * (i == 7 ? r->arg : w[order[i]]));
    T last = inv * w[0];
    r->out[15] = (float)last;
    /* FSTP empties the stack but the physical slots survive for MMX/FNSAVE. */
    r->slot[0] = inv, r->slot[1] = last, r->slot[2] = f, r->slot[3] = g;
    r->slot[4] = second, r->slot[5] = g*m[4], r->slot[6] = first, r->slot[7] = e*m[13];
}
