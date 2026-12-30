/* The size limit of the track objects (FZ_WORLD_CULL, FZ_WORLD_NEAR,
 * FZ_WORLD_SIZE in recomp_manual.c; test: forza/tests/track_cull). */
#ifndef TRACK_CULL_H
#define TRACK_CULL_H

#include <math.h>
#include <string.h>

/* Is an object of radius r, at the squared distance d2 from the camera, left
 * out for its size: its radius over its distance is below the limit, and it is
 * farther than the distance whose square is near2. limit 0 or less: no limit;
 * near2 0: the limit holds from the camera on. */
static __inline int track_too_small(float limit, float near2, float d2, float r)
{
    return limit > 0 && d2 > near2 && limit * limit * d2 > r * r;
}

/* What a mesh of the track shows, from its vertices. The bounding sphere the
 * title keeps says little about it: a tree trunk has the radius of its height,
 * a fence that of its length. */
typedef struct {
    float lo[3], hi[3];         /* the box around it, in the world */
    float size;                 /* half the side of the square it shows, about */
    int sign;                   /* a sign of the track, by its name */
} track_box;

/* Half the side of a square as large as a thing `wide` and `high` looks. A side
 * counts for no more than 4 times (the height: 8 times) the other one: a line
 * on the ground is no large thing for being long, a lamp post is seen. */
static __inline float track_size_of(float wide, float high)
{
    float w = wide < 4 * high ? wide : 4 * high, h = high < 8 * wide ? high : 8 * wide;
    return 0.5f * sqrtf(w * h);
}

/* The box of n vertices, their position (3 floats) first in every `stride`
 * bytes. 0 when one of them lies outside the sphere (centre c, radius r): then
 * these are not the vertices of this object where it stands. */
static __inline int track_box_read(track_box *b, const unsigned char *v, unsigned n, unsigned stride,
                                   const float *c, float r)
{
    float far2 = (r * 1.01f + 0.1f) * (r * 1.01f + 0.1f), wx, wz;
    unsigned i;
    int k;
    if (!n)
        return 0;
    for (i = 0; i < n; i++, v += stride) {
        float p[3], d2 = 0;
        memcpy(p, v, sizeof p);
        for (k = 0; k < 3; k++) {
            float d = p[k] - c[k];
            d2 += d * d;
            if (!i || p[k] < b->lo[k])
                b->lo[k] = p[k];
            if (!i || p[k] > b->hi[k])
                b->hi[k] = p[k];
        }
        if (!(d2 <= far2))              /* not a number: outside too */
            return 0;
    }
    wx = b->hi[0] - b->lo[0];
    wz = b->hi[2] - b->lo[2];
    b->size = track_size_of(wx > wz ? wx : wz, b->hi[1] - b->lo[1]);
    return 1;
}

/* Is the box outside the view: all of it, and 5 cm more, behind one of the n
 * planes (x, y, z, d; inside is x*px + y*py + z*pz >= d). */
static __inline int track_box_outside(const track_box *b, const volatile float *plane, int n)
{
    for (; n > 0; n--, plane += 4) {
        float x = plane[0], y = plane[1], z = plane[2];
        if (x * (x > 0 ? b->hi[0] : b->lo[0]) + y * (y > 0 ? b->hi[1] : b->lo[1])
            + z * (z > 0 ? b->hi[2] : b->lo[2]) + 0.05f < plane[3])
            return 1;
    }
    return 0;
}

/* The square of the distance to the nearest point of the box, 0 inside it. Not
 * to its middle: a wall of 400 m is beside the car while that is far ahead. */
static __inline float track_box_near2(const track_box *b, const float *at)
{
    float s = 0;
    int k;
    for (k = 0; k < 3; k++) {
        float d = at[k] < b->lo[k] ? b->lo[k] - at[k] : at[k] > b->hi[k] ? at[k] - b->hi[k] : 0;
        s += d * d;
    }
    return s;
}

/* The same rule for a card, which turns to the camera and has no box: its
 * nearest point lies r before its middle, and it shows about 0.85 r. */
static __inline int track_card_too_small(float limit, float near_m, float d2, float r)
{
    float far_m;
    if (limit <= 0)
        return 0;
    far_m = 0.85f * r / limit;
    if (far_m < near_m)
        far_m = near_m;
    return d2 > (far_m + r) * (far_m + r);
}

/* Is a mesh of the track a sign, by the name the track file gives it: "sign"
 * or "billboard" in it, but no signal and no conifer billboard (a wood). Of
 * the name `max` bytes can be read; one that does not end in them is none. */
static __inline int track_name_is_sign(const char *name, unsigned max)
{
    static const char *const word[] = { "sign", "billboard", "signal", "conifer" };
    int found[4] = { 0, 0, 0, 0 }, i, k;
    if (!memchr(name, 0, max))
        return 0;
    for (; *name; name++)
        for (i = 0; i < 4; i++) {
            for (k = 0; word[i][k] && (name[k] | 0x20) == word[i][k]; k++)
                ;
            found[i] |= !word[i][k];
        }
    return (found[0] || found[1]) && !found[2] && !found[3];
}

#endif
