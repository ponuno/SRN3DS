/* Host regression for the StartMenu stage projection.
 *
 * The menu harness builds a row-vector orthographic projection for the
 * 1280x720 SWF stage and lets d9_pica_transform() convert it to the rotated
 * PICA clip matrix.  A previous build wrote the -1/+1 translation into
 * column 3 (column-vector convention); d9_pica_transform reads row 3, so the
 * translation was dropped and every StartMenu vertex mapped outside NDC
 * (MENU_CLIP m03=0 m13=0, invisible frame).
 *
 * This test locks the convention:
 *   - translation lives in row 3 of the projection and becomes the constant
 *     term of the PICA clip rows;
 *   - stage corners map to NDC (+1,+1) / (-1,-1) and the centre to (0,0);
 *   - the column-3 form demonstrably leaves the stage outside NDC.
 */
#include "d3d9_core.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>

static void clip_point(const D9Matrix *clip, float x, float y, float *out_x,
                       float *out_y) {
    /* The colour vertex shader computes dp4(outpos.x, clip[0], (x,y,0,1)). */
    float p[4] = {x, y, 0.0f, 1.0f};
    float r[4];
    for (unsigned i = 0; i < 4; ++i) {
        r[i] = clip->m[i][0] * p[0] + clip->m[i][1] * p[1] +
               clip->m[i][2] * p[2] + clip->m[i][3] * p[3];
    }
    assert(r[3] != 0.0f);
    *out_x = r[0] / r[3];
    *out_y = r[1] / r[3];
    assert(fabsf(r[2]) <= fabsf(r[3]) + 1e-6f);
}

static int near(float a, float b) { return fabsf(a - b) < 1e-5f; }

int main(void) {
    D9Matrix world, view, projection, clip;
    d9_matrix_identity(&world);
    d9_matrix_identity(&view);

    /* The row-vector projection keeps its translation in row 3. */
    d9_stage_projection(&projection, 1280.0f, 720.0f);
    assert(near(projection.m[3][0], -1.0f));
    assert(near(projection.m[3][1], 1.0f));
    assert(near(projection.m[0][3], 0.0f));
    assert(near(projection.m[1][3], 0.0f));
    assert(near(projection.m[0][0], 2.0f / 1280.0f));
    assert(near(projection.m[1][1], -2.0f / 720.0f));

    d9_pica_transform(&clip, &world, &view, &projection);
    /* PICA rows: pica_x = y_ndc, pica_y = -x_ndc, pica_z = z_ndc - 1. */
    assert(near(clip.m[0][1], -2.0f / 720.0f));
    assert(near(clip.m[0][3], 1.0f));
    assert(near(clip.m[1][0], -2.0f / 1280.0f));
    assert(near(clip.m[1][3], 1.0f));
    assert(near(clip.m[2][2], 1.0f));
    assert(near(clip.m[2][3], -1.0f));
    assert(near(clip.m[3][3], 1.0f));

    float x, y;
    clip_point(&clip, 0.0f, 0.0f, &x, &y);
    assert(near(x, 1.0f) && near(y, 1.0f));
    clip_point(&clip, 1280.0f, 720.0f, &x, &y);
    assert(near(x, -1.0f) && near(y, -1.0f));
    clip_point(&clip, 640.0f, 360.0f, &x, &y);
    assert(near(x, 0.0f) && near(y, 0.0f));

    /* Regression shape: the old column-3 projection loses its translation, so
     * the stage's top-left lands at NDC (0,0) instead of (+1,+1) and the batch
     * is shifted a quarter off-screen. */
    D9Matrix wrong;
    d9_matrix_identity(&wrong);
    wrong.m[0][0] = 2.0f / 1280.0f;
    wrong.m[1][1] = -2.0f / 720.0f;
    wrong.m[0][3] = -1.0f;
    wrong.m[1][3] = 1.0f;
    D9Matrix wrong_clip;
    d9_pica_transform(&wrong_clip, &world, &view, &wrong);
    /* The dropped translation also leaks into clip w (row 3), so the stage
     * corner no longer maps to NDC (1,1). */
    assert(near(wrong_clip.m[0][3], 0.0f));
    assert(near(wrong_clip.m[1][3], 0.0f));
    assert(near(wrong_clip.m[3][0], -1.0f));
    clip_point(&wrong_clip, 0.0f, 0.0f, &x, &y);
    assert(!(near(x, 1.0f) && near(y, 1.0f)));

    /* Invalid dimensions leave the output untouched. */
    D9Matrix keep;
    d9_matrix_identity(&keep);
    keep.m[0][0] = 42.0f;
    d9_stage_projection(&keep, 0.0f, 720.0f);
    assert(near(keep.m[0][0], 42.0f));

    puts("stage_projection: PASS");
    return 0;
}
