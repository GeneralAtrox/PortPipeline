/* 2D in a frame larger or smaller than the guest's picture. A pretransformed
 * quad is drawn for one sample per guest pixel, half a pixel inside its
 * edges. Other samples would reach past that, into the next cell of an atlas
 * or round to the opposite edge. Hold them to the guest's own range and
 * filter between its texels. At the guest's size every sample stays put. */
static const float *corner(const FFDraw *d,u32 i,const float **uv)
{
    const FFGeometry *g=d->geometry;
    if (!g) {
        *uv=d->vertices[i].uv;
        return d->vertices[i].p;
    }
    const u8 *p=(const u8 *)g->data[g->key.input[0].slot],*t=(const u8 *)g->data[g->key.input[4].slot];
    *uv=(const float *)(t+i*g->key.stride[g->key.input[4].slot]+g->key.input[4].offset);
    return (const float *)(p+i*g->key.stride[g->key.input[0].slot]+g->key.input[0].offset);
}

static void n_fit(FFState *s,const FFDraw *d,FFRegisters *r)
{
    const u32 *t=nine.ff.stage[0];
    const FFGeometry *g=d->geometry;
    if (d->offscreen || !(d->fvf&4) || !d->texture[0] || t[11] || t[24] || g_gfx.draw_w==d->width) return;
    u32 n=d->count;
    if (g) {
        if (d->instances>1 || g->key.input[0].slot>15 || g->key.input[4].slot>15) return;
        if (d->indices) {
            u32 k=g->key.input[0].slot,stride=g->key.stride[k];
            n=stride ? (g->bytes[k]+stride-1)/stride : 0;
        }
    }
    if (n<4 || n>6) return;
    float at[2][2],uv[2][2];
    for (u32 i=0;i<n;++i) {
        const float *q,*p=corner(d,i,&q);
        for (u32 k=0;k<2;++k) {
            if (!i || p[k]<at[0][k]) { at[0][k]=p[k]; uv[0][k]=q[k]; }
            if (!i || p[k]>at[1][k]) { at[1][k]=p[k]; uv[1][k]=q[k]; }
        }
    }
    /* Upright rectangles only: each vertex is one of the four corners. */
    for (u32 i=0;i<n;++i) {
        const float *q,*p=corner(d,i,&q);
        for (u32 k=0;k<2;++k) {
            int far_edge=p[k]==at[1][k];
            if ((!far_edge && p[k]!=at[0][k]) || q[k]!=uv[far_edge][k]) return;
        }
    }
    for (u32 k=0;k<2;++k) {
        float size=at[1][k]-at[0][k];
        if (!(size>=1)) return;
        float inset=(uv[1][k]-uv[0][k])*.5f/size,a=uv[0][k]+inset,b=uv[1][k]-inset;
        r->c[72][k]=a<b ? a : b; r->c[72][k+2]=a<b ? b : a;
    }
    const u32 on=1;
    memcpy(&r->c[64][1],&on,4);
    if (s->stage[0][16]==1) s->stage[0][16]=2;
    if (s->stage[0][17]==1) s->stage[0][17]=2;
}
