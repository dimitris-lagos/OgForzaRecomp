/* Test of track_too_small (forza/src/track_cull.h). */
#include <stdio.h>
#include "track_cull.h"

static int failed;
#define CHECK(x) do { if (!(x)) { failed++; printf("line %d: %s\n", __LINE__, #x); } } while (0)

/* the rule before FZ_WORLD_NEAR */
static int before(float limit, float d2, float r)
{
    return limit > 0 && limit * limit * d2 > r * r;
}

int main(void)
{
    static const float limits[] = { -1.0f, 0.0f, 0.015f, 0.03f, 0.06f, 0.2f };
    static const float radii[] = { 0.0f, 0.5f, 2.0f, 4.0f, 7.8f, 60.0f };
    const float near2 = 130.0f * 130.0f;
    int i, k, d;

    for (i = 0; i < 6; i++)
        for (k = 0; k < 6; k++)
            for (d = 0; d <= 6000; d++) {
                float m = (float)d * 0.25f, d2 = m * m;
                /* without a near distance nothing changes */
                CHECK(track_too_small(limits[i], 0.0f, d2, radii[k]) == before(limits[i], d2, radii[k]));
                /* with one: all of it inside, the same limit behind it */
                CHECK(track_too_small(limits[i], near2, d2, radii[k])
                      == (m > 130.0f && before(limits[i], d2, radii[k])));
            }
    CHECK(!track_too_small(0.06f, near2, 60.0f * 60.0f, 2.0f));     /* a sign 60 m away */
    CHECK(track_too_small(0.06f, 0.0f, 60.0f * 60.0f, 2.0f));
    CHECK(track_too_small(0.06f, near2, 131.0f * 131.0f, 2.0f));
    CHECK(!track_too_small(0.06f, near2, 131.0f * 131.0f, 9.0f));   /* a big one stays */
    printf(failed ? "%d failed\n" : "ok\n", failed);
    return failed != 0;
}
