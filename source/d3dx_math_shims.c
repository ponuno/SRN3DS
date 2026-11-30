/* D3DX9_42 math shims: the nine pure-math exports TESV imports.  They read and
 * write guest floats only, so they need no D3D9 session and no GPU state.
 *
 * Conventions are D3DX's own (row-major matrices, row-vector transforms):
 *   D3DXMatrixMultiply(out, a, b)      out = a * b
 *   D3DXMatrixMultiplyTranspose(o,a,b) o = (a * b)^T
 *   D3DXMatrixTranspose(out, m)        out = m^T
 *   D3DXMatrixInverse(out, det, m)     out = m^-1, NULL when singular
 *   D3DXVec3TransformCoord(out, v, m)  (v,1) * m, divided by w when w != 0
 *   D3DXVec3TransformNormal(out, v, m) (v,0) * m
 *   D3DXVec3Normalize(out, v)          v / |v|, unchanged when |v| == 0
 *   D3DXPlaneNormalize(out, p)         p / |(a,b,c)|
 *   D3DXPlaneTransform(out, p, m)      p * m
 *
 * Every export is __stdcall and returns its output pointer (or NULL). */
#include "d3dx_math_shims.h"
#include "win32_shims.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static GuestMemory *memory;
static char last_error[256];
static unsigned call_count;

static uint32_t arg(CPU *c, unsigned n) { return M32(c->r[4] + 4 + n * 4); }

static void ret(CPU *c, uint32_t value, unsigned args) {
    c->r[0] = value;
    c->r[4] += 4u + 4u * args;
}

static void diagnostic(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last_error, sizeof last_error, fmt, ap);
    va_end(ap);
    fprintf(stderr, "[d3dx] %s\n", last_error);
}

static const float *in_matrix(uint32_t address, const char *who) {
    const float *p = memory ? guest_ptr(memory, address, 64u) : NULL;
    if (!p) diagnostic("%s: matrix pointer %08x is outside guest memory", who, address);
    return p;
}

static float *out_matrix(uint32_t address, const char *who) {
    float *p = memory ? guest_ptr(memory, address, 64u) : NULL;
    if (!p) diagnostic("%s: output pointer %08x is outside guest memory", who, address);
    return p;
}

static void shim_matrix_multiply(CPU *c) {
    uint32_t out = arg(c, 0);
    const float *a = in_matrix(arg(c, 1), "D3DXMatrixMultiply");
    const float *b = in_matrix(arg(c, 2), "D3DXMatrixMultiply");
    float *o = out_matrix(out, "D3DXMatrixMultiply");
    ++call_count;
    if (!a || !b || !o) { ret(c, 0, 3); return; }
    float r[16];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            double s = 0.0;
            for (int k = 0; k < 4; ++k) s += (double)a[i * 4 + k] * (double)b[k * 4 + j];
            r[i * 4 + j] = (float)s;
        }
    memcpy(o, r, sizeof r);
    ret(c, out, 3);
}

static void shim_matrix_multiply_transpose(CPU *c) {
    uint32_t out = arg(c, 0);
    const float *a = in_matrix(arg(c, 1), "D3DXMatrixMultiplyTranspose");
    const float *b = in_matrix(arg(c, 2), "D3DXMatrixMultiplyTranspose");
    float *o = out_matrix(out, "D3DXMatrixMultiplyTranspose");
    ++call_count;
    if (!a || !b || !o) { ret(c, 0, 3); return; }
    float r[16];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            double s = 0.0;
            for (int k = 0; k < 4; ++k) s += (double)a[j * 4 + k] * (double)b[k * 4 + i];
            r[i * 4 + j] = (float)s;
        }
    memcpy(o, r, sizeof r);
    ret(c, out, 3);
}

static void shim_matrix_transpose(CPU *c) {
    uint32_t out = arg(c, 0);
    const float *m = in_matrix(arg(c, 1), "D3DXMatrixTranspose");
    float *o = out_matrix(out, "D3DXMatrixTranspose");
    ++call_count;
    if (!m || !o) { ret(c, 0, 2); return; }
    float r[16];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) r[i * 4 + j] = m[j * 4 + i];
    memcpy(o, r, sizeof r);
    ret(c, out, 2);
}

static void shim_matrix_inverse(CPU *c) {
    uint32_t out = arg(c, 0), detp = arg(c, 1);
    const float *m = in_matrix(arg(c, 2), "D3DXMatrixInverse");
    float *o = out_matrix(out, "D3DXMatrixInverse");
    float *det = detp ? (memory ? guest_ptr(memory, detp, 4u) : NULL) : NULL;
    ++call_count;
    if (detp && !det) {
        diagnostic("D3DXMatrixInverse: determinant pointer %08x is outside guest memory", detp);
        ret(c, 0, 3);
        return;
    }
    if (!m || !o) { ret(c, 0, 3); return; }
    /* Gauss-Jordan with partial pivoting on doubles: the engine feeds view and
     * projection matrices whose determinants are small, so single precision is
     * not enough to decide singularity the way D3DX does. */
    double a[4][8];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            a[i][j] = (double)m[i * 4 + j];
            a[i][j + 4] = (i == j) ? 1.0 : 0.0;
        }
    double d = 1.0;
    for (int col = 0; col < 4; ++col) {
        int piv = col;
        for (int r = col + 1; r < 4; ++r)
            if (fabs(a[r][col]) > fabs(a[piv][col])) piv = r;
        if (fabs(a[piv][col]) < 1e-12) {
            if (det) *det = 0.0f;
            diagnostic("D3DXMatrixInverse: matrix is singular");
            ret(c, 0, 3);
            return;
        }
        if (piv != col) {
            for (int j = 0; j < 8; ++j) {
                double t = a[col][j];
                a[col][j] = a[piv][j];
                a[piv][j] = t;
            }
            d = -d;
        }
        d *= a[col][col];
        double inv = 1.0 / a[col][col];
        for (int j = 0; j < 8; ++j) a[col][j] *= inv;
        for (int r = 0; r < 4; ++r) {
            if (r == col) continue;
            double f = a[r][col];
            if (f == 0.0) continue;
            for (int j = 0; j < 8; ++j) a[r][j] -= f * a[col][j];
        }
    }
    float r[16];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) r[i * 4 + j] = (float)a[i][j + 4];
    memcpy(o, r, sizeof r);
    if (det) *det = (float)d;
    ret(c, out, 3);
}

static void shim_vec3_transform_coord(CPU *c) {
    uint32_t out = arg(c, 0);
    const float *v = memory ? guest_ptr(memory, arg(c, 1), 12u) : NULL;
    const float *m = in_matrix(arg(c, 2), "D3DXVec3TransformCoord");
    float *o = memory ? guest_ptr(memory, out, 12u) : NULL;
    ++call_count;
    if (!v || !m || !o) {
        if (!v || !o) diagnostic("D3DXVec3TransformCoord: vector pointer is outside guest memory");
        ret(c, 0, 3);
        return;
    }
    double x = v[0], y = v[1], z = v[2];
    double ox = x * m[0] + y * m[4] + z * m[8] + m[12];
    double oy = x * m[1] + y * m[5] + z * m[9] + m[13];
    double oz = x * m[2] + y * m[6] + z * m[10] + m[14];
    double w = x * m[3] + y * m[7] + z * m[11] + m[15];
    if (w != 0.0) { ox /= w; oy /= w; oz /= w; }
    o[0] = (float)ox; o[1] = (float)oy; o[2] = (float)oz;
    ret(c, out, 3);
}

static void shim_vec3_transform_normal(CPU *c) {
    uint32_t out = arg(c, 0);
    const float *v = memory ? guest_ptr(memory, arg(c, 1), 12u) : NULL;
    const float *m = in_matrix(arg(c, 2), "D3DXVec3TransformNormal");
    float *o = memory ? guest_ptr(memory, out, 12u) : NULL;
    ++call_count;
    if (!v || !m || !o) {
        if (!v || !o) diagnostic("D3DXVec3TransformNormal: vector pointer is outside guest memory");
        ret(c, 0, 3);
        return;
    }
    double x = v[0], y = v[1], z = v[2];
    o[0] = (float)(x * m[0] + y * m[4] + z * m[8]);
    o[1] = (float)(x * m[1] + y * m[5] + z * m[9]);
    o[2] = (float)(x * m[2] + y * m[6] + z * m[10]);
    ret(c, out, 3);
}

static void shim_vec3_normalize(CPU *c) {
    uint32_t out = arg(c, 0);
    const float *v = memory ? guest_ptr(memory, arg(c, 1), 12u) : NULL;
    float *o = memory ? guest_ptr(memory, out, 12u) : NULL;
    ++call_count;
    if (!v || !o) {
        diagnostic("D3DXVec3Normalize: vector pointer is outside guest memory");
        ret(c, 0, 2);
        return;
    }
    double x = v[0], y = v[1], z = v[2];
    double len = sqrt(x * x + y * y + z * z);
    if (len > 0.0) { x /= len; y /= len; z /= len; }
    o[0] = (float)x; o[1] = (float)y; o[2] = (float)z;
    ret(c, out, 2);
}

static void shim_plane_normalize(CPU *c) {
    uint32_t out = arg(c, 0);
    const float *p = memory ? guest_ptr(memory, arg(c, 1), 16u) : NULL;
    float *o = memory ? guest_ptr(memory, out, 16u) : NULL;
    ++call_count;
    if (!p || !o) {
        diagnostic("D3DXPlaneNormalize: plane pointer is outside guest memory");
        ret(c, 0, 2);
        return;
    }
    double a = p[0], b = p[1], cc = p[2], d = p[3];
    double len = sqrt(a * a + b * b + cc * cc);
    if (len > 0.0) { a /= len; b /= len; cc /= len; d /= len; }
    o[0] = (float)a; o[1] = (float)b; o[2] = (float)cc; o[3] = (float)d;
    ret(c, out, 2);
}

static void shim_plane_transform(CPU *c) {
    uint32_t out = arg(c, 0);
    const float *p = memory ? guest_ptr(memory, arg(c, 1), 16u) : NULL;
    const float *m = in_matrix(arg(c, 2), "D3DXPlaneTransform");
    float *o = memory ? guest_ptr(memory, out, 16u) : NULL;
    ++call_count;
    if (!p || !m || !o) {
        if (!p || !o) diagnostic("D3DXPlaneTransform: plane pointer is outside guest memory");
        ret(c, 0, 3);
        return;
    }
    double a = p[0], b = p[1], cc = p[2], d = p[3];
    o[0] = (float)(a * m[0] + b * m[4] + cc * m[8] + d * m[12]);
    o[1] = (float)(a * m[1] + b * m[5] + cc * m[9] + d * m[13]);
    o[2] = (float)(a * m[2] + b * m[6] + cc * m[10] + d * m[14]);
    o[3] = (float)(a * m[3] + b * m[7] + cc * m[11] + d * m[15]);
    ret(c, out, 3);
}

static const FnEntry entries[D3DX_MATH_I_COUNT] = {
    {D3DX_MATH_THUNK_BASE + 4u * D3DX_MATH_I_MATRIX_MULTIPLY, shim_matrix_multiply},
    {D3DX_MATH_THUNK_BASE + 4u * D3DX_MATH_I_MATRIX_MULTIPLY_TRANSPOSE, shim_matrix_multiply_transpose},
    {D3DX_MATH_THUNK_BASE + 4u * D3DX_MATH_I_MATRIX_TRANSPOSE, shim_matrix_transpose},
    {D3DX_MATH_THUNK_BASE + 4u * D3DX_MATH_I_MATRIX_INVERSE, shim_matrix_inverse},
    {D3DX_MATH_THUNK_BASE + 4u * D3DX_MATH_I_VEC3_TRANSFORM_COORD, shim_vec3_transform_coord},
    {D3DX_MATH_THUNK_BASE + 4u * D3DX_MATH_I_VEC3_TRANSFORM_NORMAL, shim_vec3_transform_normal},
    {D3DX_MATH_THUNK_BASE + 4u * D3DX_MATH_I_VEC3_NORMALIZE, shim_vec3_normalize},
    {D3DX_MATH_THUNK_BASE + 4u * D3DX_MATH_I_PLANE_NORMALIZE, shim_plane_normalize},
    {D3DX_MATH_THUNK_BASE + 4u * D3DX_MATH_I_PLANE_TRANSFORM, shim_plane_transform},
};

FnModule d3dx_math_module(void) {
    return (FnModule){"d3dx-math", entries, D3DX_MATH_I_COUNT};
}

static int same(const char *a, const char *b) {
    while (*a && *b) {
        unsigned x = (unsigned char)*a++, y = (unsigned char)*b++;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return *a == *b;
}

static const struct { const char *name; unsigned index; } names[] = {
    {"D3DXMatrixMultiply", D3DX_MATH_I_MATRIX_MULTIPLY},
    {"D3DXMatrixMultiplyTranspose", D3DX_MATH_I_MATRIX_MULTIPLY_TRANSPOSE},
    {"D3DXMatrixTranspose", D3DX_MATH_I_MATRIX_TRANSPOSE},
    {"D3DXMatrixInverse", D3DX_MATH_I_MATRIX_INVERSE},
    {"D3DXVec3TransformCoord", D3DX_MATH_I_VEC3_TRANSFORM_COORD},
    {"D3DXVec3TransformNormal", D3DX_MATH_I_VEC3_TRANSFORM_NORMAL},
    {"D3DXVec3Normalize", D3DX_MATH_I_VEC3_NORMALIZE},
    {"D3DXPlaneNormalize", D3DX_MATH_I_PLANE_NORMALIZE},
    {"D3DXPlaneTransform", D3DX_MATH_I_PLANE_TRANSFORM},
};

uint32_t d3dx_math_resolve(const PeImport *e, void *ctx) {
    (void)ctx;
    if (!e || !e->dll || !e->name) return 0;
    if (!same(e->dll, "d3dx9_42.dll") && !same(e->dll, "d3dx9_43.dll") &&
        !same(e->dll, "d3dx9.dll"))
        return 0;
    for (unsigned i = 0; i < sizeof names / sizeof names[0]; ++i)
        if (same(e->name, names[i].name))
            return D3DX_MATH_THUNK_BASE + 4u * names[i].index;
    return 0;
}

int d3dx_math_init(GuestMemory *m) {
    if (!m) return -1;
    if (win32_add_external_resolver(d3dx_math_resolve, NULL)) return -1;
    memory = m;
    last_error[0] = 0;
    call_count = 0;
    return 0;
}

void d3dx_math_shutdown(void) {
    memory = NULL;
    last_error[0] = 0;
    call_count = 0;
}

const char *d3dx_math_last_error(void) { return last_error; }
unsigned d3dx_math_calls(void) { return call_count; }
