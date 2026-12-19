/**
 * @file dcp_color.h
 * @brief DCP-0029 Consistent Color Generation (OKLCh profile matching
 *        madcore's colorutils-rs 0.8.0 implementation bit-for-bit).
 */
#ifndef DCP_COLOR_H
#define DCP_COLOR_H

#include "dcp_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Compute XEP-0392 / DCP-0029 SHA-1 hue angle in [0.0, 360.0). */
float dcp_color_str_to_angle(const char *utf8);

/** Pack 8-bit RGB channels into 0x00RRGGBB. */
uint32_t dcp_color_rgb_to_u32(uint8_t r, uint8_t g, uint8_t b);

/** Convert UTF-8 identifier to 24-bit RGB color (0x00RRGGBB) via OKLCh(0.5, 0.23, angle). */
uint32_t dcp_color_str_to_color(const char *utf8);

/** Format 0x00RRGGBB as lowercase "#rrggbb". */
void dcp_color_to_hex(uint32_t color, char out[8]);

/** DCP-0029 §4.3 canonicalization helpers. */
uint32_t dcp_color_for_contact(const char *fingerprint_upper, const char *addr, bool is_self);
uint32_t dcp_color_for_chat(const char *grpid, const char *name, bool is_single, uint32_t peer_color);

#ifdef __cplusplus
}
#endif

#endif /* DCP_COLOR_H */
