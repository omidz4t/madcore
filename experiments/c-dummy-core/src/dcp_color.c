/**
 * @file dcp_color.c
 * @brief DCP-0029 Consistent Color Generation matching madcore's
 *        colorutils-rs 0.8.0 implementation bit-for-bit.
 */
#include "dcp_color.h"
#include "dcp_crypto.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static float srgb_from_linear(float linear) {
    if (linear < 0.0f) {
        return 0.0f;
    }
    if (linear < 0.0030412825601275209f) {
        return linear * 12.92f;
    }
    if (linear < 1.0f) {
        return 1.0550107189475866f * powf(linear, 1.0f / 2.4f) - 0.0550107189475866f;
    }
    return 1.0f;
}

static uint8_t float_to_u8(float x) {
    float v = x * 255.0f;
    if (v < 0.0f) {
        v = 0.0f;
    }
    v = roundf(v);
    if (v > 255.0f) {
        v = 255.0f;
    }
    return (uint8_t)v;
}

float dcp_color_str_to_angle(const char *utf8) {
    if (!utf8) {
        return 0.0f;
    }
    uint8_t digest[20];
    dcp_sha1((const uint8_t *)utf8, strlen(utf8), digest);
    uint16_t checksum = (uint16_t)((uint16_t)digest[0] + (uint16_t)(256U * (uint16_t)digest[1]));
    return ((float)checksum / 65536.0f) * 360.0f;
}

uint32_t dcp_color_rgb_to_u32(uint8_t r, uint8_t g, uint8_t b) {
    return 65536U * (uint32_t)r + 256U * (uint32_t)g + (uint32_t)b;
}

uint32_t dcp_color_str_to_color(const char *utf8) {
    const float lightness = 0.5f;
    const float chroma = 0.23f;
    const float angle = dcp_color_str_to_angle(utf8);

    /* Match colorutils-rs 0.8.0 Oklch::to_oklab: passes angle directly as radians. */
    float a = chroma * cosf(angle);
    float b = chroma * sinf(angle);

    float l_ = lightness + 0.3963377774f * a + 0.2158037573f * b;
    float m_ = lightness - 0.1055613458f * a - 0.0638541728f * b;
    float s_ = lightness - 0.0894841775f * a - 1.2914855480f * b;

    float l = l_ * l_ * l_;
    float m = m_ * m_ * m_;
    float s = s_ * s_ * s_;

    float lin_r =  4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s;
    float lin_g = -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s;
    float lin_b = -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s;

    uint8_t r = float_to_u8(srgb_from_linear(lin_r));
    uint8_t g = float_to_u8(srgb_from_linear(lin_g));
    uint8_t bl = float_to_u8(srgb_from_linear(lin_b));
    return dcp_color_rgb_to_u32(r, g, bl);
}

void dcp_color_to_hex(uint32_t color, char out[8]) {
    snprintf(out, 8U, "#%06x", (unsigned int)(color & 0x00ffffffU));
}

uint32_t dcp_color_for_contact(const char *fingerprint_upper, const char *addr, bool is_self) {
    if (fingerprint_upper && fingerprint_upper[0] != '\0') {
        char *tmp = dcp_strdup(fingerprint_upper);
        if (!tmp) {
            return 0x808080U;
        }
        dcp_strtoupper_inplace(tmp);
        uint32_t c = dcp_color_str_to_color(tmp);
        free(tmp);
        return c;
    }
    if (is_self) {
        return 0x808080U;
    }
    if (addr && addr[0] != '\0') {
        char *tmp = dcp_strdup(addr);
        if (!tmp) {
            return 0x808080U;
        }
        dcp_strtolower_inplace(tmp);
        uint32_t c = dcp_color_str_to_color(tmp);
        free(tmp);
        return c;
    }
    return 0x808080U;
}

uint32_t dcp_color_for_chat(const char *grpid, const char *name, bool is_single, uint32_t peer_color) {
    if (is_single) {
        return peer_color;
    }
    if (grpid && grpid[0] != '\0') {
        return dcp_color_str_to_color(grpid);
    }
    if (name && name[0] != '\0') {
        return dcp_color_str_to_color(name);
    }
    return 0x000000U;
}
