/**
 * @file dcp_qr_svg.h
 * @brief Pure ISO C11 ISO/IEC 18004 QR Code (ECC Level L, Versions 1..15)
 *        SVG generator for DCP-0008 / Delta Chat JSON-RPC `create_qr_svg`.
 */
#ifndef DCP_QR_SVG_H
#define DCP_QR_SVG_H

#include "dcp_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Generate a scannable QR Code SVG image for UTF-8 text (up to 520 bytes). */
dcp_status_t dcp_qr_create_svg(const char *text, dcp_buf_t *out_svg);

#ifdef __cplusplus
}
#endif

#endif /* DCP_QR_SVG_H */
