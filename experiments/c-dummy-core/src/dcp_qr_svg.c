/**
 * @file dcp_qr_svg.c
 * @brief Pure ISO C11 ISO/IEC 18004 QR Code (ECC Level L, Versions 1..15)
 *        encoder and SVG renderer.
 */
#include "dcp_qr_svg.h"

#include <stdlib.h>
#include <string.h>

typedef struct qr_ver_info {
    int version;
    int total_cw;
    int data_cw;
    int ec_per_blk;
    int num_blks;
    int align_cnt;
    int align[4];
} qr_ver_info_t;

static const qr_ver_info_t QR_VERSIONS[15] = {
    {  1,  26,  19,  7, 1, 0, { 0,  0,  0,  0 } },
    {  2,  44,  34, 10, 1, 2, { 6, 18,  0,  0 } },
    {  3,  70,  55, 15, 1, 2, { 6, 22,  0,  0 } },
    {  4, 100,  80, 20, 1, 2, { 6, 26,  0,  0 } },
    {  5, 134, 108, 26, 1, 2, { 6, 30,  0,  0 } },
    {  6, 172, 136, 18, 2, 2, { 6, 34,  0,  0 } },
    {  7, 196, 156, 20, 2, 3, { 6, 22, 38,  0 } },
    {  8, 242, 194, 24, 2, 3, { 6, 24, 42,  0 } },
    {  9, 292, 232, 30, 2, 3, { 6, 26, 46,  0 } },
    { 10, 346, 274, 18, 4, 3, { 6, 28, 50,  0 } },
    { 11, 404, 324, 20, 4, 3, { 6, 30, 54,  0 } },
    { 12, 466, 370, 24, 4, 3, { 6, 32, 58,  0 } },
    { 13, 532, 428, 26, 4, 3, { 6, 34, 62,  0 } },
    { 14, 581, 461, 30, 4, 4, { 6, 26, 46, 66 } },
    { 15, 655, 523, 22, 6, 4, { 6, 26, 48, 70 } }
};

static uint8_t gf_mul(uint8_t x, uint8_t y) {
    uint8_t z = 0;
    for (int i = 7; i >= 0; i--) {
        z = (uint8_t)(((unsigned int)z << 1) ^ (((unsigned int)z >> 7) * 0x11DU));
        z ^= (uint8_t)((((unsigned int)y >> (unsigned int)i) & 1U) * (unsigned int)x);
    }
    return z;
}

static void rs_compute_divisor(int degree, uint8_t *out) {
    memset(out, 0, (size_t)degree);
    out[degree - 1] = 1U;
    uint8_t root = 1U;
    for (int i = 0; i < degree; i++) {
        for (int j = 0; j < degree; j++) {
            out[j] = gf_mul(out[j], root);
            if (j + 1 < degree) out[j] ^= out[j + 1];
        }
        root = gf_mul(root, 0x02U);
    }
}

static void rs_compute_remainder(const uint8_t *data, int data_len,
                                 const uint8_t *div, int degree, uint8_t *out) {
    memset(out, 0, (size_t)degree);
    for (int i = 0; i < data_len; i++) {
        uint8_t factor = (uint8_t)(data[i] ^ out[0]);
        memmove(out, out + 1, (size_t)(degree - 1));
        out[degree - 1] = 0U;
        for (int j = 0; j < degree; j++) {
            out[j] ^= gf_mul(div[j], factor);
        }
    }
}

static void set_func(uint8_t *grid, uint8_t *is_fn, int sz, int x, int y, bool dark) {
    if (x < 0 || y < 0 || x >= sz || y >= sz) return;
    int idx = y * sz + x;
    grid[idx] = dark ? 1U : 0U;
    is_fn[idx] = 1U;
}

static void draw_finder(uint8_t *grid, uint8_t *is_fn, int sz, int cx, int cy) {
    for (int dy = -4; dy <= 4; dy++) {
        for (int dx = -4; dx <= 4; dx++) {
            int adx = dx < 0 ? -dx : dx;
            int ady = dy < 0 ? -dy : dy;
            int d = adx > ady ? adx : ady;
            bool dark = (d != 2 && d != 4);
            set_func(grid, is_fn, sz, cx + dx, cy + dy, dark);
        }
    }
}

static void draw_alignment(uint8_t *grid, uint8_t *is_fn, int sz, int cx, int cy) {
    for (int dy = -2; dy <= 2; dy++) {
        for (int dx = -2; dx <= 2; dx++) {
            int adx = dx < 0 ? -dx : dx;
            int ady = dy < 0 ? -dy : dy;
            int d = adx > ady ? adx : ady;
            set_func(grid, is_fn, sz, cx + dx, cy + dy, d != 1);
        }
    }
}

static void draw_format_bits(uint8_t *grid, uint8_t *is_fn, int sz, int mask) {
    /* ECC Level L = 01 */
    uint32_t data = (uint32_t)((1U << 3) | ((uint32_t)mask & 7U));
    uint32_t rem = data;
    for (int i = 0; i < 10; i++) {
        rem = (rem << 1) ^ ((rem >> 9) * 0x537U);
    }
    uint32_t bits = ((data << 10) | rem) ^ 0x5412U;

    for (int i = 0; i <= 5; i++) set_func(grid, is_fn, sz, 8, i, ((bits >> i) & 1U) != 0U);
    set_func(grid, is_fn, sz, 8, 7, ((bits >> 6) & 1U) != 0U);
    set_func(grid, is_fn, sz, 8, 8, ((bits >> 7) & 1U) != 0U);
    set_func(grid, is_fn, sz, 7, 8, ((bits >> 8) & 1U) != 0U);
    for (int i = 9; i < 15; i++) set_func(grid, is_fn, sz, 14 - i, 8, ((bits >> i) & 1U) != 0U);

    for (int i = 0; i < 8; i++) set_func(grid, is_fn, sz, sz - 1 - i, 8, ((bits >> i) & 1U) != 0U);
    for (int i = 8; i < 15; i++) set_func(grid, is_fn, sz, 8, sz - 15 + i, ((bits >> i) & 1U) != 0U);
    set_func(grid, is_fn, sz, 8, sz - 8, true);
}

static void draw_version_bits(uint8_t *grid, uint8_t *is_fn, int sz, int version) {
    if (version < 7) return;
    uint32_t rem = (uint32_t)version;
    for (int i = 0; i < 12; i++) {
        rem = (rem << 1) ^ ((rem >> 11) * 0x1F25U);
    }
    uint32_t bits = ((uint32_t)version << 12) | rem;
    for (int i = 0; i < 18; i++) {
        bool dark = ((bits >> i) & 1U) != 0U;
        int a = sz - 11 + (i % 3);
        int b = i / 3;
        set_func(grid, is_fn, sz, a, b, dark);
        set_func(grid, is_fn, sz, b, a, dark);
    }
}

static bool mask_bit(int mask, int x, int y) {
    switch (mask) {
    case 0: return ((x + y) % 2) == 0;
    case 1: return (y % 2) == 0;
    case 2: return (x % 3) == 0;
    case 3: return ((x + y) % 3) == 0;
    case 4: return (((y / 2) + (x / 3)) % 2) == 0;
    case 5: return (((x * y) % 2) + ((x * y) % 3)) == 0;
    case 6: return ((((x * y) % 2) + ((x * y) % 3)) % 2) == 0;
    default: return ((((x + y) % 2) + ((x * y) % 3)) % 2) == 0;
    }
}

static void append_bits(uint8_t *dst, int *bit_pos, uint32_t val, int nbits) {
    for (int i = nbits - 1; i >= 0; i--) {
        if (((val >> i) & 1U) != 0U) {
            dst[*bit_pos / 8] |= (uint8_t)(1U << (7 - (*bit_pos % 8)));
        }
        (*bit_pos)++;
    }
}

dcp_status_t dcp_qr_create_svg(const char *text, dcp_buf_t *out_svg) {
    if (!text || !out_svg) return DCP_ERR_INVALID_ARG;
    size_t tlen = strlen(text);

    const qr_ver_info_t *vi = NULL;
    for (int i = 0; i < 15; i++) {
        int cc_bits = (QR_VERSIONS[i].version <= 9) ? 8 : 16;
        size_t max_bytes = (size_t)((QR_VERSIONS[i].data_cw * 8 - 4 - cc_bits) / 8);
        if (tlen <= max_bytes) {
            vi = &QR_VERSIONS[i];
            break;
        }
    }
    if (!vi) return DCP_ERR_LIMIT;

    /* 1. Encode byte-mode data bitstream + pad codewords */
    uint8_t data_cw[600];
    memset(data_cw, 0, sizeof(data_cw));
    int bit_pos = 0;
    int cc_bits = (vi->version <= 9) ? 8 : 16;
    append_bits(data_cw, &bit_pos, 0x04U, 4);
    append_bits(data_cw, &bit_pos, (uint32_t)tlen, cc_bits);
    for (size_t i = 0; i < tlen; i++) {
        append_bits(data_cw, &bit_pos, (uint8_t)text[i], 8);
    }
    int cap_bits = vi->data_cw * 8;
    int term = cap_bits - bit_pos;
    if (term > 4) term = 4;
    if (term > 0) append_bits(data_cw, &bit_pos, 0U, term);
    while ((bit_pos % 8) != 0) bit_pos++;
    int cw_idx = bit_pos / 8;
    bool pad_toggle = false;
    while (cw_idx < vi->data_cw) {
        data_cw[cw_idx++] = pad_toggle ? 0x11U : 0xECU;
        pad_toggle = !pad_toggle;
    }

    /* 2. Split into blocks, compute Reed-Solomon EC, and interleave */
    uint8_t div[32];
    rs_compute_divisor(vi->ec_per_blk, div);

    int short_len = vi->data_cw / vi->num_blks;
    int num_long = vi->data_cw % vi->num_blks;
    int num_short = vi->num_blks - num_long;

    uint8_t blk_data[8][128];
    uint8_t blk_ec[8][32];
    int blk_lens[8];
    int offset = 0;
    for (int b = 0; b < vi->num_blks; b++) {
        int blen = short_len + (b >= num_short ? 1 : 0);
        blk_lens[b] = blen;
        memcpy(blk_data[b], data_cw + offset, (size_t)blen);
        rs_compute_remainder(blk_data[b], blen, div, vi->ec_per_blk, blk_ec[b]);
        offset += blen;
    }

    uint8_t final_cw[700];
    int fpos = 0;
    int max_blen = short_len + (num_long > 0 ? 1 : 0);
    for (int i = 0; i < max_blen; i++) {
        for (int b = 0; b < vi->num_blks; b++) {
            if (i < blk_lens[b]) final_cw[fpos++] = blk_data[b][i];
        }
    }
    for (int i = 0; i < vi->ec_per_blk; i++) {
        for (int b = 0; b < vi->num_blks; b++) {
            final_cw[fpos++] = blk_ec[b][i];
        }
    }

    /* 3. Lay out function patterns on matrix */
    int sz = 17 + 4 * vi->version;
    size_t cells = (size_t)(sz * sz);
    uint8_t *grid = (uint8_t *)calloc(cells, 1U);
    uint8_t *is_fn = (uint8_t *)calloc(cells, 1U);
    if (!grid || !is_fn) {
        free(grid);
        free(is_fn);
        return DCP_ERR_NOMEM;
    }

    for (int i = 0; i < sz; i++) {
        set_func(grid, is_fn, sz, 6, i, (i % 2) == 0);
        set_func(grid, is_fn, sz, i, 6, (i % 2) == 0);
    }
    draw_finder(grid, is_fn, sz, 3, 3);
    draw_finder(grid, is_fn, sz, sz - 4, 3);
    draw_finder(grid, is_fn, sz, 3, sz - 4);
    for (int i = 0; i < vi->align_cnt; i++) {
        for (int j = 0; j < vi->align_cnt; j++) {
            if ((i == 0 && j == 0) ||
                (i == 0 && j == vi->align_cnt - 1) ||
                (i == vi->align_cnt - 1 && j == 0)) {
                continue;
            }
            draw_alignment(grid, is_fn, sz, vi->align[i], vi->align[j]);
        }
    }
    draw_format_bits(grid, is_fn, sz, 0);
    draw_version_bits(grid, is_fn, sz, vi->version);

    /* 4. Place data + EC bits in zigzag order and apply mask 0 */
    int bit_idx = 0;
    int total_bits = fpos * 8;
    for (int right = sz - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        for (int vert = 0; vert < sz; vert++) {
            for (int j = 0; j < 2; j++) {
                int x = right - j;
                bool upward = (((right + 1) & 2) == 0);
                int y = upward ? (sz - 1 - vert) : vert;
                if (!is_fn[y * sz + x]) {
                    bool dark = false;
                    if (bit_idx < total_bits) {
                        unsigned int byte_val = (unsigned int)final_cw[bit_idx / 8];
                        unsigned int shift = (unsigned int)(7 - (bit_idx % 8));
                        dark = ((byte_val >> shift) & 1U) != 0U;
                        bit_idx++;
                    }
                    if (mask_bit(0, x, y)) dark = !dark;
                    grid[y * sz + x] = dark ? 1U : 0U;
                }
            }
        }
    }

    /* 5. Render clean SVG with 4-module quiet zone */
    const int border = 4;
    int view = sz + border * 2;
    dcp_buf_clear(out_svg);
    dcp_buf_append_printf(out_svg,
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 %d %d\" shape-rendering=\"crispEdges\">\n"
        "<rect width=\"100%%\" height=\"100%%\" fill=\"#ffffff\"/>\n"
        "<path fill=\"#000000\" d=\"",
        view, view);
    for (int y = 0; y < sz; y++) {
        for (int x = 0; x < sz; x++) {
            if (grid[y * sz + x]) {
                dcp_buf_append_printf(out_svg, "M%d,%dh1v1h-1z", x + border, y + border);
            }
        }
    }
    dcp_status_t st = dcp_buf_append_str(out_svg, "\"/>\n</svg>\n");

    free(grid);
    free(is_fn);
    return st;
}
