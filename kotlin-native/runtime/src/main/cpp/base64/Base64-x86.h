/*
 * Copyright 2010-2026 JetBrains s.r.o. Use of this source code is governed by the Apache 2.0 license
 * that can be found in the LICENSE file.
 */

#include <cstdint>
#include <cstring>

#include <immintrin.h>

// The way 3 bytes are split into 4 values, and joined from them, was published by Wojciech Muła and Daniel Lemire.

namespace {

#pragma clang attribute push(__attribute__((target("sse4.1"))), apply_to = function)

struct Base64SSE {
    // Added to a value to get its symbol. Indices: 0 for a-z, 1-10 for 0-9, 11 and 12 for the last two symbols, 13 for A-Z.
    static __m128i symbolOffsets(bool urlSafe) {
        char digit = '0' - 52;
        return _mm_setr_epi8(
                'a' - 26, digit, digit, digit, digit, digit, digit, digit, digit, digit, digit,
                (urlSafe ? '-' : '+') - 62, (urlSafe ? '_' : '/') - 63, 'A', 0, 0);
    }

    static int32_t encode(const uint8_t* source, uint8_t* destination, int32_t groups, bool urlSafe) {
        const __m128i offsets = symbolOffsets(urlSafe);
        const __m128i spread = _mm_setr_epi8(1, 0, 2, 1, 4, 3, 5, 4, 7, 6, 8, 7, 10, 9, 11, 10);
        int32_t done = 0;
        // Reads 16 bytes, and uses 12 of them.
        for (; groups - done >= 6; done += 4, source += 12, destination += 16) {
            __m128i input = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(source)), spread);
            __m128i values = _mm_or_si128(
                    _mm_mulhi_epu16(_mm_and_si128(input, _mm_set1_epi32(0x0FC0FC00)), _mm_set1_epi32(0x04000040)),
                    _mm_mullo_epi16(_mm_and_si128(input, _mm_set1_epi32(0x003F03F0)), _mm_set1_epi32(0x01000010)));
            __m128i isUppercase = _mm_cmpgt_epi8(_mm_set1_epi8(26), values);
            __m128i kind = _mm_or_si128(_mm_subs_epu8(values, _mm_set1_epi8(51)), _mm_and_si128(isUppercase, _mm_set1_epi8(13)));
            __m128i symbols = _mm_add_epi8(values, _mm_shuffle_epi8(offsets, kind));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(destination), symbols);
        }
        return done;
    }

    // Finds the symbols from `first` to `first + count - 1`. Adds them to `valid`, and their values, which start with `value`, to `values`.
    static void addRange(__m128i symbols, char first, int count, int value, __m128i& valid, __m128i& values) {
        __m128i index = _mm_sub_epi8(symbols, _mm_set1_epi8(first));
        __m128i isInRange = _mm_cmpeq_epi8(_mm_min_epu8(index, _mm_set1_epi8(count - 1)), index);
        valid = _mm_or_si128(valid, isInRange);
        values = _mm_or_si128(values, _mm_and_si128(isInRange, _mm_add_epi8(index, _mm_set1_epi8(value))));
    }

    static int32_t decode(const uint8_t* source, uint8_t* destination, int32_t groups, bool urlSafe) {
        const char symbol62 = urlSafe ? '-' : '+', symbol63 = urlSafe ? '_' : '/';
        const __m128i join = _mm_setr_epi8(2, 1, 0, 6, 5, 4, 10, 9, 8, 14, 13, 12, -1, -1, -1, -1);
        int32_t done = 0;
        for (; groups - done >= 4; done += 4, source += 16, destination += 12) {
            __m128i symbols = _mm_loadu_si128(reinterpret_cast<const __m128i*>(source));
            __m128i valid = _mm_setzero_si128(), values = _mm_setzero_si128();
            addRange(symbols, 'A', 26, 0, valid, values);
            addRange(symbols, 'a', 26, 26, valid, values);
            addRange(symbols, '0', 10, 52, valid, values);
            addRange(symbols, symbol62, 1, 62, valid, values);
            addRange(symbols, symbol63, 1, 63, valid, values);
            if (_mm_movemask_epi8(valid) != 0xFFFF) break;
            __m128i pairs = _mm_maddubs_epi16(values, _mm_set1_epi32(0x01400140));
            __m128i bytes = _mm_shuffle_epi8(_mm_madd_epi16(pairs, _mm_set1_epi32(0x00011000)), join);
            _mm_storel_epi64(reinterpret_cast<__m128i*>(destination), bytes);
            int32_t last = _mm_extract_epi32(bytes, 2);
            std::memcpy(destination + 8, &last, 4);
        }
        return done;
    }
};

#pragma clang attribute pop

#pragma clang attribute push(__attribute__((target("avx2"))), apply_to = function)

struct Base64AVX2 {
    static int32_t encode(const uint8_t* source, uint8_t* destination, int32_t groups, bool urlSafe) {
        const __m256i offsets = _mm256_broadcastsi128_si256(Base64SSE::symbolOffsets(urlSafe));
        const __m256i spread = _mm256_broadcastsi128_si256(_mm_setr_epi8(1, 0, 2, 1, 4, 3, 5, 4, 7, 6, 8, 7, 10, 9, 11, 10));
        int32_t done = 0;
        // Reads 28 bytes, and uses 24 of them.
        for (; groups - done >= 10; done += 8, source += 24, destination += 32) {
            __m256i input = _mm256_inserti128_si256(
                    _mm256_castsi128_si256(_mm_loadu_si128(reinterpret_cast<const __m128i*>(source))),
                    _mm_loadu_si128(reinterpret_cast<const __m128i*>(source + 12)), 1);
            input = _mm256_shuffle_epi8(input, spread);
            __m256i values = _mm256_or_si256(
                    _mm256_mulhi_epu16(_mm256_and_si256(input, _mm256_set1_epi32(0x0FC0FC00)), _mm256_set1_epi32(0x04000040)),
                    _mm256_mullo_epi16(_mm256_and_si256(input, _mm256_set1_epi32(0x003F03F0)), _mm256_set1_epi32(0x01000010)));
            __m256i isUppercase = _mm256_cmpgt_epi8(_mm256_set1_epi8(26), values);
            __m256i kind = _mm256_or_si256(
                    _mm256_subs_epu8(values, _mm256_set1_epi8(51)), _mm256_and_si256(isUppercase, _mm256_set1_epi8(13)));
            __m256i symbols = _mm256_add_epi8(values, _mm256_shuffle_epi8(offsets, kind));
            _mm256_storeu_si256(reinterpret_cast<__m256i*>(destination), symbols);
        }
        return done;
    }

    static void addRange(__m256i symbols, char first, int count, int value, __m256i& valid, __m256i& values) {
        __m256i index = _mm256_sub_epi8(symbols, _mm256_set1_epi8(first));
        __m256i isInRange = _mm256_cmpeq_epi8(_mm256_min_epu8(index, _mm256_set1_epi8(count - 1)), index);
        valid = _mm256_or_si256(valid, isInRange);
        values = _mm256_or_si256(values, _mm256_and_si256(isInRange, _mm256_add_epi8(index, _mm256_set1_epi8(value))));
    }

    static int32_t decode(const uint8_t* source, uint8_t* destination, int32_t groups, bool urlSafe) {
        const char symbol62 = urlSafe ? '-' : '+', symbol63 = urlSafe ? '_' : '/';
        const __m256i join = _mm256_broadcastsi128_si256(_mm_setr_epi8(2, 1, 0, 6, 5, 4, 10, 9, 8, 14, 13, 12, -1, -1, -1, -1));
        const __m256i joinHalves = _mm256_setr_epi32(0, 1, 2, 4, 5, 6, 3, 7);
        int32_t done = 0;
        for (; groups - done >= 8; done += 8, source += 32, destination += 24) {
            __m256i symbols = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(source));
            __m256i valid = _mm256_setzero_si256(), values = _mm256_setzero_si256();
            addRange(symbols, 'A', 26, 0, valid, values);
            addRange(symbols, 'a', 26, 26, valid, values);
            addRange(symbols, '0', 10, 52, valid, values);
            addRange(symbols, symbol62, 1, 62, valid, values);
            addRange(symbols, symbol63, 1, 63, valid, values);
            if (_mm256_movemask_epi8(valid) != -1) break;
            __m256i pairs = _mm256_maddubs_epi16(values, _mm256_set1_epi32(0x01400140));
            __m256i bytes = _mm256_shuffle_epi8(_mm256_madd_epi16(pairs, _mm256_set1_epi32(0x00011000)), join);
            bytes = _mm256_permutevar8x32_epi32(bytes, joinHalves);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(destination), _mm256_castsi256_si128(bytes));
            _mm_storel_epi64(reinterpret_cast<__m128i*>(destination + 16), _mm256_extracti128_si256(bytes, 1));
        }
        return done;
    }
};

#pragma clang attribute pop

int32_t encodeVectors(const uint8_t* source, uint8_t* destination, int32_t groups, bool urlSafe) {
    if (groups < 6) return 0;
    int32_t done = __builtin_cpu_supports("avx2") ? Base64AVX2::encode(source, destination, groups, urlSafe) : 0;
    if (!__builtin_cpu_supports("sse4.1")) return done;
    return done + Base64SSE::encode(source + 3 * static_cast<size_t>(done), destination + 4 * static_cast<size_t>(done), groups - done, urlSafe);
}

int32_t decodeVectors(const uint8_t* source, uint8_t* destination, int32_t groups, bool urlSafe) {
    if (groups < 4) return 0;
    int32_t done = __builtin_cpu_supports("avx2") ? Base64AVX2::decode(source, destination, groups, urlSafe) : 0;
    if (!__builtin_cpu_supports("sse4.1")) return done;
    return done + Base64SSE::decode(source + 4 * static_cast<size_t>(done), destination + 3 * static_cast<size_t>(done), groups - done, urlSafe);
}

} // namespace
