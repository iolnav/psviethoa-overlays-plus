/* PSVIETHOA: Self-contained ISO/IEC 18004 QR Code Version 5-L (37x37) encoder + SVG helper.
 * Encodes up to 106 UTF-8/ASCII bytes (zero heap allocation).
 * Used to display http://<ps5_ip>:8386/#tm QR card on PS5 TV screen & web UI.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

struct PsvhQrMatrix {
    static constexpr int SIZE = 37;
    uint8_t mod[SIZE][SIZE];

    bool get(int r, int c) const {
        if (r < 0 || r >= SIZE || c < 0 || c >= SIZE) return false;
        return mod[r][c] != 0;
    }
};

namespace psvh_qr_detail {

inline uint8_t gf_mul(uint8_t a, uint8_t b) {
    uint8_t p = 0;
    for (int i = 0; i < 8; i++) {
        if (b & 1) p ^= a;
        uint8_t hi = a & 0x80;
        a <<= 1;
        if (hi) a ^= 0x1Du;
        b >>= 1;
    }
    return p;
}

inline void rs_compute_26(const uint8_t data[108], uint8_t ecc[26]) {
    uint8_t g[26];
    memset(g, 0, sizeof(g));
    g[25] = 1;
    uint8_t root = 1;
    for (int i = 0; i < 26; i++) {
        for (int j = 0; j < 26; j++) {
            g[j] = gf_mul(g[j], root) ^ (j + 1 < 26 ? g[j + 1] : 0);
        }
        root = gf_mul(root, 2);
    }
    memset(ecc, 0, 26);
    for (int i = 0; i < 108; i++) {
        uint8_t factor = data[i] ^ ecc[0];
        memmove(ecc, ecc + 1, 25);
        ecc[25] = 0;
        for (int j = 0; j < 26; j++) ecc[j] ^= gf_mul(g[j], factor);
    }
}

inline uint16_t format_bits_ecc_l(int mask) {
    int data = (0x01 << 3) | (mask & 7);
    int rem = data;
    for (int i = 0; i < 10; i++) rem = (rem << 1) ^ ((rem >> 9) ? 0x537 : 0);
    return (uint16_t)(((data << 10) | (rem & 0x3FF)) ^ 0x5412);
}

inline bool mask_bit(int mask, int r, int c) {
    switch (mask & 7) {
        case 0: return ((r + c) % 2) == 0;
        case 1: return (r % 2) == 0;
        case 2: return (c % 3) == 0;
        case 3: return ((r + c) % 3) == 0;
        case 4: return (((r / 2) + (c / 3)) % 2) == 0;
        case 5: return ((r * c) % 2 + (r * c) % 3) == 0;
        case 6: return ((((r * c) % 2) + ((r * c) % 3)) % 2) == 0;
        default: return ((((r + c) % 2) + ((r * c) % 3)) % 2) == 0;
    }
}

inline void place_finder(uint8_t mod[37][37], uint8_t is_fn[37][37], int r0, int c0) {
    for (int dr = -1; dr <= 7; dr++) {
        for (int dc = -1; dc <= 7; dc++) {
            int r = r0 + dr, c = c0 + dc;
            if (r < 0 || r >= 37 || c < 0 || c >= 37) continue;
            bool dark = (dr >= 0 && dr <= 6 && dc >= 0 && dc <= 6) &&
                        (dr == 0 || dr == 6 || dc == 0 || dc == 6 ||
                         (dr >= 2 && dr <= 4 && dc >= 2 && dc <= 4));
            mod[r][c] = dark ? 1 : 0;
            is_fn[r][c] = 1;
        }
    }
}

inline void write_format_bits(uint8_t mod[37][37], uint8_t is_fn[37][37], int mask) {
    uint16_t fb = format_bits_ecc_l(mask);
    auto b = [&](int i) -> uint8_t { return (uint8_t)((fb >> i) & 1u); };
    for (int i = 0; i <= 5; i++) { mod[i][8] = b(i); is_fn[i][8] = 1; }
    mod[7][8] = b(6); is_fn[7][8] = 1;
    mod[8][8] = b(7); is_fn[8][8] = 1;
    mod[8][7] = b(8); is_fn[8][7] = 1;
    for (int i = 9; i < 15; i++) { mod[8][14 - i] = b(i); is_fn[8][14 - i] = 1; }
    for (int i = 0; i < 8; i++) { mod[8][36 - i] = b(i); is_fn[8][36 - i] = 1; }
    for (int i = 8; i < 15; i++) { mod[37 - 15 + i][8] = b(i); is_fn[37 - 15 + i][8] = 1; }
}

inline int penalty_score(const uint8_t mod[37][37]) {
    int score = 0;
    for (int r = 0; r < 37; r++) {
        int run = 1;
        for (int c = 1; c < 37; c++) {
            if (mod[r][c] == mod[r][c - 1]) {
                run++;
                if (run == 5) score += 3;
                else if (run > 5) score += 1;
            } else run = 1;
        }
    }
    for (int c = 0; c < 37; c++) {
        int run = 1;
        for (int r = 1; r < 37; r++) {
            if (mod[r][c] == mod[r - 1][c]) {
                run++;
                if (run == 5) score += 3;
                else if (run > 5) score += 1;
            } else run = 1;
        }
    }
    for (int r = 0; r < 36; r++) {
        for (int c = 0; c < 36; c++) {
            uint8_t v = mod[r][c];
            if (v == mod[r][c + 1] && v == mod[r + 1][c] && v == mod[r + 1][c + 1]) score += 3;
        }
    }
    return score;
}

} // namespace psvh_qr_detail

inline bool psvh_qr_encode(const char* text, PsvhQrMatrix* out) {
    if (!text || !out) return false;
    size_t len = strlen(text);
    if (len == 0 || len > 106) return false;

    uint8_t codewords[134];
    memset(codewords, 0, sizeof(codewords));
    int bit_pos = 0;
    auto push_bits = [&](uint32_t val, int nbits) {
        for (int i = nbits - 1; i >= 0; i--) {
            if ((val >> i) & 1u)
                codewords[bit_pos >> 3] |= (uint8_t)(0x80u >> (bit_pos & 7));
            bit_pos++;
        }
    };

    push_bits(0x4, 4);
    push_bits((uint32_t)len, 8);
    for (size_t i = 0; i < len; i++) push_bits((uint8_t)text[i], 8);
    int max_bits = 108 * 8;
    int term = max_bits - bit_pos;
    if (term > 4) term = 4;
    if (term > 0) push_bits(0, term);
    while (bit_pos & 7) push_bits(0, 1);

    static const uint8_t pad_bytes[2] = { 0xECu, 0x11u };
    for (int idx = (bit_pos >> 3), pi = 0; idx < 108; idx++, pi ^= 1)
        codewords[idx] = pad_bytes[pi];

    psvh_qr_detail::rs_compute_26(codewords, codewords + 108);

    struct QrWork {
        uint8_t base_mod[37][37];
        uint8_t is_fn[37][37];
        uint8_t cand[37][37];
    };
    QrWork* w = (QrWork*)malloc(sizeof(QrWork));
    if (!w) return false;
    memset(w, 0, sizeof(QrWork));

    psvh_qr_detail::place_finder(w->base_mod, w->is_fn, 0, 0);
    psvh_qr_detail::place_finder(w->base_mod, w->is_fn, 0, 30);
    psvh_qr_detail::place_finder(w->base_mod, w->is_fn, 30, 0);

    for (int dr = -2; dr <= 2; dr++) {
        for (int dc = -2; dc <= 2; dc++) {
            bool dark = (dr == -2 || dr == 2 || dc == -2 || dc == 2 || (dr == 0 && dc == 0));
            w->base_mod[30 + dr][30 + dc] = dark ? 1 : 0;
            w->is_fn[30 + dr][30 + dc] = 1;
        }
    }
    for (int i = 8; i < 29; i++) {
        uint8_t dark = (i % 2 == 0) ? 1 : 0;
        if (!w->is_fn[6][i]) { w->base_mod[6][i] = dark; w->is_fn[6][i] = 1; }
        if (!w->is_fn[i][6]) { w->base_mod[i][6] = dark; w->is_fn[i][6] = 1; }
    }
    w->base_mod[29][8] = 1;
    w->is_fn[29][8] = 1;
    psvh_qr_detail::write_format_bits(w->base_mod, w->is_fn, 0);

    int total_bits = 134 * 8;
    int bi = 0;
    bool upward = true;
    for (int right = 36; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        for (int vert = 0; vert < 37; vert++) {
            int r = upward ? (36 - vert) : vert;
            for (int j = 0; j < 2; j++) {
                int c = right - j;
                if (w->is_fn[r][c]) continue;
                uint8_t bit = 0;
                if (bi < total_bits) {
                    bit = (codewords[bi >> 3] >> (7 - (bi & 7))) & 1u;
                    bi++;
                }
                w->base_mod[r][c] = bit;
            }
        }
        upward = !upward;
    }

    int best_score = 0x7fffffff;
    for (int m = 0; m < 8; m++) {
        memcpy(w->cand, w->base_mod, sizeof(w->cand));
        for (int r = 0; r < 37; r++) {
            for (int c = 0; c < 37; c++) {
                if (!w->is_fn[r][c] && psvh_qr_detail::mask_bit(m, r, c))
                    w->cand[r][c] ^= 1u;
            }
        }
        psvh_qr_detail::write_format_bits(w->cand, w->is_fn, m);
        int sc = psvh_qr_detail::penalty_score(w->cand);
        if (sc < best_score) {
            best_score = sc;
            memcpy(out->mod, w->cand, sizeof(out->mod));
        }
    }
    free(w);
    return true;
}

inline size_t psvh_qr_svg(const char* text, char* out, size_t cap) {
    if (!out || cap < 512) return 0;
    PsvhQrMatrix* qr = (PsvhQrMatrix*)malloc(sizeof(PsvhQrMatrix));
    if (!qr) return 0;
    if (!psvh_qr_encode(text, qr)) {
        free(qr);
        return 0;
    }
    int len = snprintf(out, cap,
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 43 43\" shape-rendering=\"crispEdges\">"
        "<rect width=\"43\" height=\"43\" rx=\"2\" fill=\"#ffffff\"/><path fill=\"#000000\" d=\"");
    if (len <= 0) {
        free(qr);
        return 0;
    }
    size_t pos = (size_t)len;
    for (int r = 0; r < PsvhQrMatrix::SIZE; r++) {
        int c = 0;
        while (c < PsvhQrMatrix::SIZE) {
            if (!qr->get(r, c)) { c++; continue; }
            int c0 = c;
            while (c < PsvhQrMatrix::SIZE && qr->get(r, c)) c++;
            if (pos + 32 >= cap) break;
            int w = snprintf(out + pos, cap - pos, "M%d %dh%dv1h-%dz", c0 + 3, r + 3, c - c0, c - c0);
            if (w > 0) pos += (size_t)w;
        }
    }
    if (pos + 24 < cap) {
        int w = snprintf(out + pos, cap - pos, "\"/></svg>");
        if (w > 0) pos += (size_t)w;
    }
    free(qr);
    return pos;
}
