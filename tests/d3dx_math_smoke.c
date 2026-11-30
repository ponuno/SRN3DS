/* D3DX9_42 math shims: import resolution plus the nine functions against known
 * matrices and vectors.  Expected values are the D3DX definitions (row-major
 * matrices, row-vector transforms), computed by hand in the comments. */
#include "d3dx_math_shims.h"
#include "n3ds_lift_runtime.h"
#include "win32_shims.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define SCRATCH 0x10010000u
#define M1 (SCRATCH + 0x000)
#define M2 (SCRATCH + 0x100)
#define MOUT (SCRATCH + 0x200)
#define V1 (SCRATCH + 0x300)
#define VOUT (SCRATCH + 0x310)
#define P1 (SCRATCH + 0x320)
#define POUT (SCRATCH + 0x330)
#define DET (SCRATCH + 0x340)

typedef struct {
    GuestMemory memory;
    CPU cpu;
    FnModule table;
} H;

static void wr(H *h, uint32_t address, const void *data, size_t bytes) {
    assert(!guest_write(&h->memory, address, data, bytes));
}
static void wrf(H *h, uint32_t address, const float *v, unsigned n) {
    wr(h, address, v, (size_t)n * sizeof(float));
}
static void rdf(H *h, uint32_t address, float *v, unsigned n) {
    assert(!guest_read(&h->memory, address, v, (size_t)n * sizeof(float)));
}

static uint32_t invoke(H *h, unsigned index, const uint32_t *args, unsigned n) {
    uint32_t target = D3DX_MATH_THUNK_BASE + 4u * index, result = 0;
    assert(!n3ds_lift_invoke(&h->cpu, target, args, n, &result));
    return result;
}

static void test_resolution(void) {
    PeImport e;
    memset(&e, 0, sizeof e);
    e.dll = "d3dx9_42.dll";
    e.name = "D3DXMatrixMultiply";
    assert(d3dx_math_resolve(&e, NULL) ==
           D3DX_MATH_THUNK_BASE + 4u * D3DX_MATH_I_MATRIX_MULTIPLY);
    e.name = "D3DXPlaneTransform";
    assert(d3dx_math_resolve(&e, NULL) ==
           D3DX_MATH_THUNK_BASE + 4u * D3DX_MATH_I_PLANE_TRANSFORM);
    e.name = "D3DXCreateTextureFromFileInMemory";   /* belongs to another module */
    assert(d3dx_math_resolve(&e, NULL) == 0);
    e.dll = "kernel32.dll";
    e.name = "Sleep";
    assert(d3dx_math_resolve(&e, NULL) == 0);
}

static void test_matrix_multiply(H *h) {
    /* A = [1 2 3 4; 5 6 7 8; 9 10 11 12; 13 14 15 16]
     * B = identity scaled by 2 on the diagonal.
     * A*B doubles every column: element (i,j) = A(i,j) * 2. */
    float a[16], b[16] = {0}, out[16];
    for (int i = 0; i < 16; ++i) a[i] = (float)(i + 1);
    b[0] = b[5] = b[10] = b[15] = 2.0f;
    wrf(h, M1, a, 16);
    wrf(h, M2, b, 16);
    uint32_t args[3] = {MOUT, M1, M2};
    assert(invoke(h, D3DX_MATH_I_MATRIX_MULTIPLY, args, 3) == MOUT);
    rdf(h, MOUT, out, 16);
    for (int i = 0; i < 16; ++i) assert(fabsf(out[i] - a[i] * 2.0f) < 1e-6f);

    /* MultiplyTranspose of the same pair transposes the product. */
    assert(invoke(h, D3DX_MATH_I_MATRIX_MULTIPLY_TRANSPOSE, args, 3) == MOUT);
    rdf(h, MOUT, out, 16);
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            assert(fabsf(out[i * 4 + j] - a[j * 4 + i] * 2.0f) < 1e-6f);
}

static void test_matrix_transpose(H *h) {
    float a[16], out[16];
    for (int i = 0; i < 16; ++i) a[i] = (float)i;
    wrf(h, M1, a, 16);
    uint32_t args[2] = {MOUT, M1};
    assert(invoke(h, D3DX_MATH_I_MATRIX_TRANSPOSE, args, 2) == MOUT);
    rdf(h, MOUT, out, 16);
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) assert(out[i * 4 + j] == a[j * 4 + i]);
}

static void test_matrix_inverse(H *h) {
    /* Scale(2,4,8) * Translate? Keep it simple: a diagonal matrix is its own
     * inverse up to the reciprocal, and the determinant is the product. */
    float a[16] = {2, 0, 0, 0, 0, 4, 0, 0, 0, 0, 8, 0, 0, 0, 0, 1};
    float out[16], det = 0;
    wrf(h, M1, a, 16);
    uint32_t args[3] = {MOUT, DET, M1};
    assert(invoke(h, D3DX_MATH_I_MATRIX_INVERSE, args, 3) == MOUT);
    rdf(h, MOUT, out, 16);
    assert(fabsf(out[0] - 0.5f) < 1e-6f);
    assert(fabsf(out[5] - 0.25f) < 1e-6f);
    assert(fabsf(out[10] - 0.125f) < 1e-6f);
    assert(fabsf(out[15] - 1.0f) < 1e-6f);
    rdf(h, DET, &det, 1);
    assert(fabsf(det - 64.0f) < 1e-4f);

    /* Singular matrix: NULL result and a zero determinant. */
    float s[16] = {1, 2, 3, 4, 2, 4, 6, 8, 0, 0, 1, 0, 0, 0, 0, 1};
    wrf(h, M1, s, 16);
    det = 123.0f;
    wrf(h, DET, &det, 1);
    assert(invoke(h, D3DX_MATH_I_MATRIX_INVERSE, args, 3) == 0);
    rdf(h, DET, &det, 1);
    assert(det == 0.0f);
}

static void test_vec3(H *h) {
    /* Translate(10,20,30): a point transform picks up the translation, a
     * normal transform does not. */
    float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 10, 20, 30, 1};
    float v[3] = {1, 2, 3}, out[3];
    wrf(h, M1, m, 16);
    wrf(h, V1, v, 3);
    uint32_t args[3] = {VOUT, V1, M1};
    assert(invoke(h, D3DX_MATH_I_VEC3_TRANSFORM_COORD, args, 3) == VOUT);
    rdf(h, VOUT, out, 3);
    assert(fabsf(out[0] - 11.0f) < 1e-5f && fabsf(out[1] - 22.0f) < 1e-5f &&
           fabsf(out[2] - 33.0f) < 1e-5f);
    assert(invoke(h, D3DX_MATH_I_VEC3_TRANSFORM_NORMAL, args, 3) == VOUT);
    rdf(h, VOUT, out, 3);
    assert(fabsf(out[0] - 1.0f) < 1e-5f && fabsf(out[1] - 2.0f) < 1e-5f &&
           fabsf(out[2] - 3.0f) < 1e-5f);

    /* Normalize(3,0,4) -> (0.6,0,0.8); Normalize(0,0,0) stays zero. */
    float n[3] = {3, 0, 4};
    wrf(h, V1, n, 3);
    uint32_t na[2] = {VOUT, V1};
    assert(invoke(h, D3DX_MATH_I_VEC3_NORMALIZE, na, 2) == VOUT);
    rdf(h, VOUT, out, 3);
    assert(fabsf(out[0] - 0.6f) < 1e-5f && fabsf(out[1]) < 1e-6f &&
           fabsf(out[2] - 0.8f) < 1e-5f);
    float z[3] = {0, 0, 0};
    wrf(h, V1, z, 3);
    assert(invoke(h, D3DX_MATH_I_VEC3_NORMALIZE, na, 2) == VOUT);
    rdf(h, VOUT, out, 3);
    assert(out[0] == 0.0f && out[1] == 0.0f && out[2] == 0.0f);
}

static void test_plane(H *h) {
    /* Plane (0,3,4,10) normalizes to (0,0.6,0.8,2). */
    float p[4] = {0, 3, 4, 10}, out[4];
    wrf(h, P1, p, 4);
    uint32_t pa[2] = {POUT, P1};
    assert(invoke(h, D3DX_MATH_I_PLANE_NORMALIZE, pa, 2) == POUT);
    rdf(h, POUT, out, 4);
    assert(fabsf(out[0]) < 1e-6f && fabsf(out[1] - 0.6f) < 1e-5f &&
           fabsf(out[2] - 0.8f) < 1e-5f && fabsf(out[3] - 2.0f) < 1e-5f);

    /* D3DXPlaneTransform is p * M with the row-vector convention, so the
     * translation column feeds the normal components:
     *   a' = a*m11 + b*m21 + c*m31 + d*m41 = 0 + 0 + 0 + 10*1  = 10
     *   b' = a*m12 + b*m22 + c*m32 + d*m42 = 3 + 0 + 0 + 10*2  = 23
     *   c' = a*m13 + b*m23 + c*m33 + d*m43 = 0 + 4 + 0 + 10*3  = 34
     *   d' = a*m14 + b*m24 + c*m34 + d*m44 = 0 + 0 + 0 + 10*1  = 10 */
    float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 2, 3, 1};
    wrf(h, M1, m, 16);
    uint32_t ta[3] = {POUT, P1, M1};
    assert(invoke(h, D3DX_MATH_I_PLANE_TRANSFORM, ta, 3) == POUT);
    rdf(h, POUT, out, 4);
    assert(fabsf(out[0] - 10.0f) < 1e-5f && fabsf(out[1] - 23.0f) < 1e-5f &&
           fabsf(out[2] - 34.0f) < 1e-5f && fabsf(out[3] - 10.0f) < 1e-5f);
}

int main(void) {
    H h;
    memset(&h, 0, sizeof h);
    guest_init(&h.memory, 2u << 20);
    assert(!guest_map(&h.memory, SCRATCH, 0x4000));
    n3ds_lift_init_cpu(&h.cpu, SCRATCH + 0x3000, 0);
    assert(!d3dx_math_init(&h.memory));
    h.table = d3dx_math_module();
    assert(!n3ds_lift_bind_modules(&h.memory, &h.table, 1));

    test_resolution();
    test_matrix_multiply(&h);
    test_matrix_transpose(&h);
    test_matrix_inverse(&h);
    test_vec3(&h);
    test_plane(&h);

    assert(d3dx_math_calls() >= 10);
    /* The singular-matrix case above is the only expected diagnostic. */
    assert(strstr(d3dx_math_last_error(), "singular") != NULL);
    unsigned calls = d3dx_math_calls();
    d3dx_math_shutdown();
    printf("d3dx math shims: PASS (%u calls)\n", calls);
    return 0;
}
