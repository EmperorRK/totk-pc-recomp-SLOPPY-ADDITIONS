// Phase 10C: matrix helpers for the temporal reprojection, apart from the GPU so they can be tested.
//
// Convention, pinned by how hwrt_trace.comp already unprojects:
//     view.x = clip.x / px,  view.y = clip.y / py,  view.z = -clip.w
// so clip = (px * view.x, py * view.y, ?, -view.z). That projection has NO usable z row: its matrix is singular, so it
// cannot be inverted (measured - the naive VP inversion test failed exactly there). The camera inverse is also not needed,
// because the view matrix is rigid: its inverse is the transposed basis with the camera position, which is what these
// helpers build instead.
//
// Column-major like GLSL/Vulkan: m[col * 4 + row].
#ifndef RT_MATRIX_H
#define RT_MATRIX_H

#include <math.h>
#include <string.h>

typedef struct {
    float basis[9];     // world basis: column i is the camera's world-space axis i = transpose of the view rotation
    float pos[3];       // camera position in world space
} RtCamInv;

static inline void rt_mat_identity(float *m) {
    for (int i = 0; i < 16; i++) m[i] = (i % 5 == 0) ? 1.0f : 0.0f;
}

// out = a * b, column-major.
static inline void rt_mat_mul(float *out, const float *a, const float *b) {
    float r[16];
    for (int c = 0; c < 4; c++)
        for (int row = 0; row < 4; row++) {
            float s = 0.0f;
            for (int k = 0; k < 4; k++) s += a[k * 4 + row] * b[c * 4 + k];
            r[c * 4 + row] = s;
        }
    memcpy(out, r, sizeof r);
}

// The 4x4 view matrix from the port's three rows (cam->view[0..11], row-major 3x4).
static inline void rt_mat_view_from_rows(float *out, const float *rows) {
    for (int c = 0; c < 4; c++) {
        out[c * 4 + 0] = rows[c];
        out[c * 4 + 1] = rows[4 + c];
        out[c * 4 + 2] = rows[8 + c];
        out[c * 4 + 3] = (c == 3) ? 1.0f : 0.0f;
    }
}

// clip = (px * view.x, py * view.y, 0, -view.z). Only xy and w matter for reprojection.
static inline void rt_mat_perspective(float *out, float px, float py) {
    rt_mat_identity(out);
    out[0] = px;
    out[5] = py;
    out[10] = 0.0f;
    out[11] = -1.0f;    // w = -view.z
    out[15] = 0.0f;
}

// The rigid inverse of a view matrix: world = basis * view + pos.
static inline void rt_cam_inv_from_rows(RtCamInv *out, const float *rows) {
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) out->basis[c * 3 + r] = rows[r * 4 + c];   // transpose of the rotation
    const float t[3] = {rows[3], rows[7], rows[11]};
    for (int r = 0; r < 3; r++) {
        float s = 0.0f;
        for (int c = 0; c < 3; c++) s += out->basis[r * 3 + c] * t[c];
        out->pos[r] = -s;
    }
}

// world -> view, given the view rows. Used by the tests and by the CPU side when it needs the view position.
static inline void rt_world_to_view(const float *rows, const float w[3], float out[3]) {
    for (int r = 0; r < 3; r++)
        out[r] = rows[r * 4 + 0] * w[0] + rows[r * 4 + 1] * w[1] + rows[r * 4 + 2] * w[2] + rows[r * 4 + 3];
}

// view -> world through the rigid inverse.
static inline void rt_view_to_world(const RtCamInv *ci, const float v[3], float out[3]) {
    for (int r = 0; r < 3; r++)
        out[r] = ci->basis[r * 3 + 0] * v[0] + ci->basis[r * 3 + 1] * v[1] + ci->basis[r * 3 + 2] * v[2] + ci->pos[r];
}

#endif
