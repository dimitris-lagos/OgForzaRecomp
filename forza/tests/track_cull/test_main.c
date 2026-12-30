/* Test of forza/src/track_cull.h. */
#include <stdio.h>
#include "track_cull.h"

static int failed;
#define CHECK(x) do { if (!(x)) { failed++; printf("line %d: %s\n", __LINE__, #x); } } while (0)

/* the rule before FZ_WORLD_NEAR */
static int before(float limit, float d2, float r)
{
    return limit > 0 && limit * limit * d2 > r * r;
}

/* is a point of the box in front of every plane; the box is sampled finely */
static int any_inside(const track_box *b, const float *plane, int n)
{
    int i, j, k, q;
    for (i = 0; i <= 8; i++)
        for (j = 0; j <= 8; j++)
            for (k = 0; k <= 8; k++) {
                float x = b->lo[0] + (b->hi[0] - b->lo[0]) * (float)i / 8, y = b->lo[1] + (b->hi[1] - b->lo[1]) * (float)j / 8;
                float z = b->lo[2] + (b->hi[2] - b->lo[2]) * (float)k / 8;
                for (q = 0; q < n && plane[4 * q] * x + plane[4 * q + 1] * y + plane[4 * q + 2] * z >= plane[4 * q + 3]; q++)
                    ;
                if (q == n)
                    return 1;
            }
    return 0;
}

static unsigned seed = 1;
static float some(float from, float to)
{
    seed = seed * 1103515245u + 12345u;
    return from + (to - from) * (float)(seed >> 8 & 0xFFFF) / 65535.0f;
}

static void boxes(void)
{
    /* a trunk 1 m thick and 30 m high at x 100, 20 bytes a vertex */
    float v[4][5] = { { 100, 0, 0 }, { 101, 0, 1 }, { 100, 30, 1 }, { 101, 30, 0 } };
    const float c[3] = { 100.5f, 15, 0.5f }, wrong[3] = { 300, 15, 0 };
    float plane[24];
    track_box b;
    int i, k, kept = 0, out = 0;

    CHECK(track_box_read(&b, (const unsigned char *)v, 4, 20, c, 15.02f));
    CHECK(b.lo[0] == 100 && b.hi[0] == 101 && b.lo[1] == 0 && b.hi[1] == 30 && b.lo[2] == 0 && b.hi[2] == 1);
    CHECK(b.size > 1.4f && b.size < 1.5f);                              /* half of sqrt(1 * 8) */
    CHECK(!track_box_read(&b, (const unsigned char *)v, 4, 20, wrong, 15.02f)); /* it stands elsewhere */
    CHECK(!track_box_read(&b, (const unsigned char *)v, 4, 20, c, 5.0f));
    CHECK(!track_box_read(&b, (const unsigned char *)v, 0, 20, c, 15.02f));
    v[2][1] = (float)sqrt(-1.0);
    CHECK(!track_box_read(&b, (const unsigned char *)v, 4, 20, c, 15.02f));

    CHECK(track_size_of(10, 10) == 5);
    CHECK(track_size_of(200, 0) == 0);
    CHECK(track_size_of(200, 1) == track_size_of(4, 1));                /* a long line on the ground */
    CHECK(track_size_of(0.5f, 40) == track_size_of(0.5f, 4));

    /* what is behind a plane is out, what has a point in the view never is */
    for (i = 0; i < 20000; i++) {
        int in, o;
        for (k = 0; k < 3; k++) {
            b.lo[k] = some(-50, 50);
            b.hi[k] = b.lo[k] + some(0, 60);
        }
        for (k = 0; k < 24; k++)
            plane[k] = k % 4 == 3 ? some(-40, 40) : some(-1, 1);
        in = any_inside(&b, plane, 6);
        o = track_box_outside(&b, plane, 6);
        CHECK(!(in && o));
        kept += in;
        out += o;
    }
    CHECK(kept > 100 && out > 100);

    /* the pit wall of the Alpine: 402 m long, 4 m high; its middle is 150 m
     * ahead when its near end is already beside the camera */
    {
        const float at[3] = { 0, 1.5f, 0 }, in[3] = { 100, 1, 9.2f }, above[3] = { 100, 10, 9.2f };
        const float near2 = 130.0f * 130.0f;
        b.lo[0] = -51; b.hi[0] = 351; b.lo[1] = 0; b.hi[1] = 4; b.lo[2] = 9; b.hi[2] = 9.5f;
        b.size = track_size_of(402, 4);
        CHECK(track_box_near2(&b, at) == 81);
        CHECK(track_box_near2(&b, in) == 0);
        CHECK(track_box_near2(&b, above) == 36);
        CHECK(!track_too_small(0.03f, near2, track_box_near2(&b, at), b.size));
        /* a piece of the wall of tyres: drawn up to 130 m, however small, and
         * behind that by its size */
        b.lo[0] = 129; b.hi[0] = 135; b.lo[1] = 0; b.hi[1] = 0.8f; b.lo[2] = -1; b.hi[2] = 1;
        b.size = track_size_of(6, 0.8f);
        CHECK(!track_too_small(0.03f, near2, track_box_near2(&b, at), b.size));
        b.lo[0] = 131;
        CHECK(track_too_small(0.03f, near2, track_box_near2(&b, at), b.size));
        CHECK(!track_too_small(0.03f, near2, track_box_near2(&b, at), 4.0f));
    }
    CHECK(!track_card_too_small(0.03f, 130, 133.0f * 133.0f, 4));       /* 0.85 * 4 / 0.03 = 113: the near distance decides, 130 + 4 */
    CHECK(track_card_too_small(0.03f, 130, 135.0f * 135.0f, 4));
    CHECK(!track_card_too_small(0.03f, 130, 290.0f * 290.0f, 10));      /* 283 + 10 */
    CHECK(track_card_too_small(0.03f, 130, 294.0f * 294.0f, 10));
    CHECK(!track_card_too_small(0, 130, 9000.0f * 9000.0f, 1));
}

static void names(void)
{
    CHECK(track_name_is_sign("sign_roadside_11", sizeof "sign_roadside_11"));
    CHECK(track_name_is_sign("Tracksigns_02", sizeof "Tracksigns_02"));
    CHECK(track_name_is_sign("BillboardWide", sizeof "BillboardWide"));
    CHECK(track_name_is_sign("house_a1_b2_SIGN", sizeof "house_a1_b2_SIGN"));
    CHECK(!track_name_is_sign("crossingsignal_05z", sizeof "crossingsignal_05z"));
    CHECK(!track_name_is_sign("tallconiferbillboard_07", sizeof "tallconiferbillboard_07"));
    CHECK(!track_name_is_sign("trunktall_01", sizeof "trunktall_01"));
    CHECK(!track_name_is_sign("sig", sizeof "sig"));
    CHECK(!track_name_is_sign("", sizeof ""));
    CHECK(!track_name_is_sign("sign", 4));          /* its end lies behind what can be read */
    CHECK(track_name_is_sign("sign", 5));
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
    boxes();
    names();
    printf(failed ? "%d failed\n" : "ok\n", failed);
    return failed != 0;
}
