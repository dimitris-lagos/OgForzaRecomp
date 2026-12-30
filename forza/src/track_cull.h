/* The size limit of the track objects (FZ_WORLD_CULL, FZ_WORLD_NEAR in
 * recomp_manual.c; test: forza/tests/track_cull). */
#ifndef TRACK_CULL_H
#define TRACK_CULL_H

/* Is an object of radius r, at the squared distance d2 from the camera, left
 * out for its size: its radius over its distance is below the limit, and it is
 * farther than the distance whose square is near2. limit 0 or less: no limit;
 * near2 0: the limit holds from the camera on. */
static __inline int track_too_small(float limit, float near2, float d2, float r)
{
    return limit > 0 && d2 > near2 && limit * limit * d2 > r * r;
}

#endif
