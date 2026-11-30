#pragma once
#include <stdint.h>
#include "guest.h"
#include "pe_imports.h"
#include "rt_table.h"

/* Host shims for the D3DX9_42 *math* exports TESV imports.  They are pure
 * functions over guest float data, so they run on the host with no GPU session.
 *
 *   D3DXMatrixMultiply            out = M1 * M2            (row-major, D3DX)
 *   D3DXMatrixMultiplyTranspose   out = (M1 * M2)^T
 *   D3DXMatrixTranspose           out = M^T
 *   D3DXMatrixInverse             out = M^-1, NULL when singular, det optional
 *   D3DXVec3TransformCoord        (x,y,z,1) * M, divided by w
 *   D3DXVec3TransformNormal       (x,y,z,0) * M
 *   D3DXVec3Normalize             v / |v|, unchanged when |v| == 0
 *   D3DXPlaneNormalize            (a,b,c,d) / |(a,b,c)|
 *   D3DXPlaneTransform            p * M (row-vector convention)
 *
 * Thunks live at D3DX_MATH_THUNK_BASE + 4*i, disjoint from the texture
 * (0xfd000000), surface (0xfd010000) and win32 (0xff000000) windows.  Bind the
 * FnModule with n3ds_lift_bind_modules(), then call d3dx_math_init(); it needs
 * only guest memory, no D3D9 device. */

#define D3DX_MATH_THUNK_BASE UINT32_C(0xfd020000)

enum {
    D3DX_MATH_I_MATRIX_MULTIPLY = 0,
    D3DX_MATH_I_MATRIX_MULTIPLY_TRANSPOSE,
    D3DX_MATH_I_MATRIX_TRANSPOSE,
    D3DX_MATH_I_MATRIX_INVERSE,
    D3DX_MATH_I_VEC3_TRANSFORM_COORD,
    D3DX_MATH_I_VEC3_TRANSFORM_NORMAL,
    D3DX_MATH_I_VEC3_NORMALIZE,
    D3DX_MATH_I_PLANE_NORMALIZE,
    D3DX_MATH_I_PLANE_TRANSFORM,
    D3DX_MATH_I_COUNT
};

FnModule d3dx_math_module(void);
/* 0 on success (resolver installed), -1 on invalid memory or duplicate. */
int d3dx_math_init(GuestMemory *m);
void d3dx_math_shutdown(void);
uint32_t d3dx_math_resolve(const PeImport *entry, void *ctx);
/* Last named diagnostic, or "" when the last call succeeded. */
const char *d3dx_math_last_error(void);
unsigned d3dx_math_calls(void);
