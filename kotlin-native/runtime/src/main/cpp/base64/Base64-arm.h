/*
 * Copyright 2010-2026 JetBrains s.r.o. Use of this source code is governed by the Apache 2.0 license
 * that can be found in the LICENSE file.
 */

#include <cstdint>

#include <arm_neon.h>

namespace {

int32_t encodeVectors(const uint8_t* source, uint8_t* destination, int32_t groups, bool urlSafe) {
    if (groups < 16) return 0;
    const uint8x16x4_t alphabet = vld1q_u8_x4(reinterpret_cast<const uint8_t*>(
            urlSafe ? "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"
                    : "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"));
    const uint8x16_t mask = vdupq_n_u8(0x3F);
    int32_t done = 0;
    for (; groups - done >= 16; done += 16, source += 48, destination += 64) {
        uint8x16x3_t bytes = vld3q_u8(source);
        uint8x16x4_t symbols;
        symbols.val[0] = vqtbl4q_u8(alphabet, vshrq_n_u8(bytes.val[0], 2));
        symbols.val[1] = vqtbl4q_u8(alphabet, vandq_u8(vsliq_n_u8(vshrq_n_u8(bytes.val[1], 4), bytes.val[0], 4), mask));
        symbols.val[2] = vqtbl4q_u8(alphabet, vandq_u8(vsliq_n_u8(vshrq_n_u8(bytes.val[2], 6), bytes.val[1], 2), mask));
        symbols.val[3] = vqtbl4q_u8(alphabet, vandq_u8(bytes.val[2], mask));
        vst4q_u8(destination, symbols);
    }
    return done;
}

// Finds the symbols from `first` to `first + count - 1`. Adds them to `valid`, and their values, which start with `value`, to `values`.
inline void addRange(uint8x16_t symbols, char first, int count, int value, uint8x16_t& valid, uint8x16_t& values) {
    uint8x16_t index = vsubq_u8(symbols, vdupq_n_u8(first));
    uint8x16_t isInRange = vcltq_u8(index, vdupq_n_u8(count));
    valid = vorrq_u8(valid, isInRange);
    values = vorrq_u8(values, vandq_u8(isInRange, vaddq_u8(index, vdupq_n_u8(value))));
}

int32_t decodeVectors(const uint8_t* source, uint8_t* destination, int32_t groups, bool urlSafe) {
    const char symbol62 = urlSafe ? '-' : '+', symbol63 = urlSafe ? '_' : '/';
    int32_t done = 0;
    for (; groups - done >= 16; done += 16, source += 64, destination += 48) {
        uint8x16x4_t symbols = vld4q_u8(source);
        uint8x16_t allValid = vdupq_n_u8(0xFF);
        uint8x16_t values[4];
        for (int i = 0; i < 4; ++i) {
            uint8x16_t valid = vdupq_n_u8(0);
            values[i] = vdupq_n_u8(0);
            addRange(symbols.val[i], 'A', 26, 0, valid, values[i]);
            addRange(symbols.val[i], 'a', 26, 26, valid, values[i]);
            addRange(symbols.val[i], '0', 10, 52, valid, values[i]);
            addRange(symbols.val[i], symbol62, 1, 62, valid, values[i]);
            addRange(symbols.val[i], symbol63, 1, 63, valid, values[i]);
            allValid = vandq_u8(allValid, valid);
        }
        if (vminvq_u8(allValid) != 0xFF) break;
        uint8x16x3_t bytes;
        bytes.val[0] = vorrq_u8(vshlq_n_u8(values[0], 2), vshrq_n_u8(values[1], 4));
        bytes.val[1] = vorrq_u8(vshlq_n_u8(values[1], 4), vshrq_n_u8(values[2], 2));
        bytes.val[2] = vorrq_u8(vshlq_n_u8(values[2], 6), values[3]);
        vst3q_u8(destination, bytes);
    }
    return done;
}

} // namespace
