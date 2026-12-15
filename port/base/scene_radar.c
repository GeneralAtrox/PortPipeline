/* Nearest existing: frame_capture.c logs a frame but retains no geometry.
 * Each matched rigid draw proposes a camera transform. The one supported
 * by the most draws wins; prefer a larger reference on ties. */
#include "scene_radar.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

enum { LIMIT = 2048, PROBES = 32 };
typedef struct { double x, y, z; } Vec;
typedef struct Draw {
    uint32_t tag;
    unsigned n, a, b, c;
    float p[RADAR_SAMPLES][3], box[4], depth;
    Vec center;
    double span, scale, motion, area;
    struct Draw *old, *next;
} Draw;
typedef struct { Vec origin, x, y, z; } Basis;
typedef struct { Basis from, to; double scale; } Camera;
static Draw frames[2][LIMIT], *lookup[LIMIT], *top[RADAR_TOP];
static unsigned bank, used, listed;
int scene_radar_active;

static Vec sub(Vec a, Vec b) { return (Vec){a.x-b.x, a.y-b.y, a.z-b.z}; }
static Vec mul(Vec a, double k) { return (Vec){a.x*k, a.y*k, a.z*k}; }
static double dot(Vec a, Vec b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
static Vec cross(Vec a, Vec b) {
    return (Vec){a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x};
}
static double sq(Vec v) { return dot(v,v); }
static Vec unit(Vec v) { return mul(v, 1 / sqrt(sq(v))); }
static Vec scaled(Vec v, double s) { return (Vec){v.x*s, v.y*s, v.z}; }
static Vec point(const Draw *d, unsigned i) {
    return (Vec){d->p[i][0], d->p[i][1], d->p[i][2]};
}

void scene_radar_begin_frame(void)
{
    used = 0;
    scene_radar_active = 1;
}

/* The ordered pair distances fingerprint the rigid shape. In homogeneous
 * coordinates an unknown focal length scales X,Y equally. Solve for its
 * inverse squared from s^2 * change(X^2+Y^2) = -change(Z^2) over edges. */
static void match(Draw *d)
{
    Draw **link = &lookup[d->tag % LIMIT];
    while (*link && ((*link)->tag != d->tag || (*link)->n != d->n)) link = &(*link)->next;
    Draw *o = *link;
    if (!o) return;
    *link = o->next;
    double aa = 0, ab = 0, bb = 0, energy = 0;
    for (unsigned i = 1; i < d->n; i++) {
        for (unsigned j = 0; j < i; j++) {
            Vec u = sub(point(o,i), point(o,j)), v = sub(point(d,i), point(d,j));
            double a = (u.x*u.x + u.y*u.y) - (v.x*v.x + v.y*v.y);
            double b = v.z*v.z - u.z*u.z;
            aa += a*a; ab += a*b; bb += b*b;
            energy += sq(u)*sq(u);
            if (sq(u) > d->span) d->span = sq(u), d->a = i, d->b = j;
        }
    }
    double k = aa > energy*1e-10 && aa - 2*ab + bb > energy*1e-10 ? ab/aa : 1;
    if (k < 0.01 || k > 100) k = 1;
    if (aa*k*k - 2*k*ab + bb <= 1e-5*energy) d->old = o, d->scale = sqrt(k);
}

void scene_radar_record_draw(uint32_t tag, const float p[][3], unsigned count, const float box[4], float depth)
{
    if (!scene_radar_active || used == LIMIT || !count || !p || !box || !isfinite(depth)) return;
    for (unsigned i = 0; i < 4; i++) if (!isfinite(box[i])) return;
    if (box[2] <= box[0] || box[3] <= box[1]) return;
    Draw *d = &frames[bank][used];
    d->tag = tag;
    d->depth = depth;
    d->area = ((double)box[2]-box[0])*((double)box[3]-box[1]);
    memcpy(d->box, box, sizeof d->box);
    d->n = count > RADAR_SAMPLES ? RADAR_SAMPLES : count;
    Vec sum = {0};
    for (unsigned i = 0; i < d->n; i++) {
        const float *v = p[scene_radar_index(i,count)];
        for (unsigned j = 0; j < 3; j++) if (!isfinite(v[j])) return;
        memcpy(d->p[i], v, sizeof d->p[i]);
        sum.x += v[0]; sum.y += v[1]; sum.z += v[2];
    }
    d->center = mul(sum, 1.0/d->n);
    d->span = d->motion = 0;
    d->old = NULL;
    match(d);
    used++;
}

void scene_radar_project(uint32_t tag, const float p[][3], unsigned n, RadarView v)
{
    float b[] = {320,240,0,0};
    double depth = 0;
    unsigned visible = 0;
    if (!n || n > RADAR_SAMPLES || !p) return;
    for (unsigned i = 0; i < n; i++) {
        float w = p[i][2];
        if (!(w > 0)) continue;
        float x = v.x + v.sx*(p[i][0]/w), y = v.y + v.sy*(p[i][1]/w);
        b[0] = fminf(b[0],x); b[1] = fminf(b[1],y);
        b[2] = fmaxf(b[2],x); b[3] = fmaxf(b[3],y);
        depth += w;
        visible++;
    }
    if (!visible) return;
    b[0] = fmaxf(b[0],v.left); b[1] = fmaxf(b[1],v.top);
    b[2] = fminf(b[2],v.right); b[3] = fminf(b[3],v.bottom);
    scene_radar_record_draw(tag, p, n, b, (float)(depth/visible));
}

/* A well-separated triangle fixes a right-handed frame, including on
 * planar walls. Translation comes from the full sample centroid. */
static int basis(Basis *r, const Draw *d, const Draw *key)
{
    double s = key->scale;
    Vec a = point(d,key->a);
    Vec x = scaled(sub(point(d,key->b),a),s);
    Vec z = cross(x,scaled(sub(point(d,key->c),a),s));
    if (!sq(x) || sq(z) <= sq(x)*sq(x)*1e-10) return 0;
    r->origin = scaled(d->center,s);
    r->x = unit(x); r->z = unit(z);
    r->y = cross(r->z,r->x);
    return 1;
}

static Vec local(const Basis *r, Vec p)
{
    Vec v = sub(p,r->origin);
    return (Vec){dot(r->x,v), dot(r->y,v), dot(r->z,v)};
}

static double residual(const Camera *cam, Vec old, Vec now)
{
    return sq(sub(local(&cam->from,scaled(old,cam->scale)), local(&cam->to,scaled(now,cam->scale))));
}

static double noise(const Draw *d) { return 1e-6*d->span + 1e-12*(1 + sq(d->center)); }

static void compensate(Draw *draw)
{
    Camera best = {0};
    unsigned votes = 0, probes = 0;
    double span = 0;
    for (unsigned i = 0; i < used; i++) {
        Draw *d = draw+i, *o = d->old;
        if (!o || !d->span || (probes >= PROBES && d->span <= span)) continue;
        Vec a = point(o,d->a), x = sub(point(o,d->b),a);
        double height = 0;
        d->c = 0;
        for (unsigned j = 0; j < d->n; j++) {
            double h = sq(cross(x,sub(point(o,j),a)));
            if (h > height) d->c = j, height = h;
        }
        Camera cam;
        cam.scale = d->scale;
        if (!basis(&cam.from,o,d) || !basis(&cam.to,d,d)) continue;
        probes++;
        unsigned support = 0;
        for (Draw *q = draw; q < draw+used; q++)
            if (q->old && residual(&cam,q->old->center,q->center) <= noise(q)) support++;
        if (support > votes || (support == votes && d->span > span))
            best = cam, votes = support, span = d->span;
    }
    if (!votes) return;
    for (Draw *d = draw; d < draw+used; d++) if (d->old) {
        double err = 0;
        for (unsigned j = 0; j < d->n; j++)
            err += residual(&best,point(d->old,j),point(d,j));
        if (err/d->n > noise(d)) d->motion = sqrt(err/d->n);
    }
}

void scene_radar_end_frame(void)
{
    if (!scene_radar_active) return;
    scene_radar_active = 0;
    Draw *draw = frames[bank];
    compensate(draw);
    memset(lookup, 0, sizeof lookup);
    listed = 0;
    for (unsigned i = used; i; i--) {
        Draw *d = draw+i-1;
        unsigned h = d->tag % LIMIT, pos = 0;
        d->next = lookup[h];
        lookup[h] = d;
        while (pos < listed && (top[pos]->motion > d->motion ||
               (top[pos]->motion == d->motion && top[pos]->area > d->area))) pos++;
        if (pos == RADAR_TOP) continue;
        if (listed < RADAR_TOP) listed++;
        for (unsigned j = listed-1; j > pos; j--) top[j] = top[j-1];
        top[pos] = d;
    }
    bank ^= 1;
}

size_t scene_radar_format_json(char *buf, size_t cap)
{
    static const char start[] = "{\"objects\":[";
    if (!buf || !cap) return 0;
    *buf = 0;
    if (cap < sizeof start + 2) return 0;
    size_t at = sizeof start - 1;
    memcpy(buf,start,at);
    for (unsigned i = 0; i < listed; i++) {
        const Draw *d = top[i];
        const float *b = d->box;
        double w = (double)b[2]-b[0], h = (double)b[3]-b[1];
        int n = snprintf(buf+at,cap-at,"%s{\"tag\":%u,\"cx\":%.7g,\"cy\":%.7g,\"w\":%.7g,"
                         "\"h\":%.7g,\"depth\":%.7g,\"moving\":%.7g}", i ? "," : "", d->tag,
                         b[0]+w/2, b[1]+h/2, w, h, d->depth, d->motion);
        if (n < 0 || (size_t)n > cap-at-3) { *buf = 0; return 0; }
        at += (size_t)n;
    }
    memcpy(buf+at,"]}",3);
    return at+2;
}
