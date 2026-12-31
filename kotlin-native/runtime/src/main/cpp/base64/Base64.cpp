/*
 * Copyright 2010-2026 JetBrains s.r.o. Use of this source code is governed by the Apache 2.0 license
 * that can be found in the LICENSE file.
 */

#include "base64/Base64.h"

#include <array>

#include "Natives.h"

#if defined(__x86_64__) or defined(__i386__)
#include "base64/Base64-x86.h"
#elif defined(__aarch64__) and defined(__ARM_NEON)
#include "base64/Base64-arm.h"
#else

namespace {

// Vector implementations process as many groups as they can, and return their number.
int32_t encodeVectors(const uint8_t*, uint8_t*, int32_t, bool) {
    return 0;
}

int32_t decodeVectors(const uint8_t*, uint8_t*, int32_t, bool) {
    return 0;
}

} // namespace

#endif

namespace {

constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
constexpr char kUrlSafeAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

constexpr uint8_t kInvalid = 0xFF;

constexpr std::array<uint8_t, 256> valuesOf(const char* alphabet) {
    std::array<uint8_t, 256> result{};
    for (auto& value : result) value = kInvalid;
    for (int i = 0; i < 64; ++i) result[static_cast<uint8_t>(alphabet[i])] = i;
    return result;
}

constexpr auto kValues = valuesOf(kAlphabet);
constexpr auto kUrlSafeValues = valuesOf(kUrlSafeAlphabet);

} // namespace

void kotlin::base64::encodeGroupsScalar(const uint8_t* source, uint8_t* destination, int32_t groups, bool urlSafe) noexcept {
    const char* alphabet = urlSafe ? kUrlSafeAlphabet : kAlphabet;
    for (; groups > 0; --groups, source += 3, destination += 4) {
        uint32_t bits = (source[0] << 16) | (source[1] << 8) | source[2];
        destination[0] = alphabet[bits >> 18];
        destination[1] = alphabet[(bits >> 12) & 0x3F];
        destination[2] = alphabet[(bits >> 6) & 0x3F];
        destination[3] = alphabet[bits & 0x3F];
    }
}

int32_t kotlin::base64::decodeGroupsScalar(const uint8_t* source, uint8_t* destination, int32_t groups, bool urlSafe) noexcept {
    const auto& values = urlSafe ? kUrlSafeValues : kValues;
    for (int32_t group = 0; group < groups; ++group, source += 4, destination += 3) {
        uint32_t value0 = values[source[0]], value1 = values[source[1]], value2 = values[source[2]], value3 = values[source[3]];
        if ((value0 | value1 | value2 | value3) == kInvalid) return group;
        uint32_t bits = (value0 << 18) | (value1 << 12) | (value2 << 6) | value3;
        destination[0] = bits >> 16;
        destination[1] = bits >> 8;
        destination[2] = bits;
    }
    return groups;
}

void kotlin::base64::encodeGroups(const uint8_t* source, uint8_t* destination, int32_t groups, bool urlSafe) noexcept {
    int32_t done = encodeVectors(source, destination, groups, urlSafe);
    encodeGroupsScalar(source + 3 * static_cast<size_t>(done), destination + 4 * static_cast<size_t>(done), groups - done, urlSafe);
}

int32_t kotlin::base64::decodeGroups(const uint8_t* source, uint8_t* destination, int32_t groups, bool urlSafe) noexcept {
    // Vector implementations also stop before a vector with an invalid symbol.
    int32_t done = decodeVectors(source, destination, groups, urlSafe);
    return done + decodeGroupsScalar(source + 4 * static_cast<size_t>(done), destination + 3 * static_cast<size_t>(done), groups - done, urlSafe);
}

extern "C" void Kotlin_Base64_unsafeEncodeGroups(
        KConstRef source, KInt sourceOffset, KRef destination, KInt destinationOffset, KInt groups, KBoolean urlSafe) {
    kotlin::base64::encodeGroups(
            reinterpret_cast<const uint8_t*>(ByteArrayAddressOfElementAt(source->array(), sourceOffset)),
            reinterpret_cast<uint8_t*>(ByteArrayAddressOfElementAt(destination->array(), destinationOffset)), groups, urlSafe);
}

extern "C" KInt Kotlin_Base64_unsafeDecodeGroups(
        KConstRef source, KInt sourceOffset, KRef destination, KInt destinationOffset, KInt groups, KBoolean urlSafe) {
    return kotlin::base64::decodeGroups(
            reinterpret_cast<const uint8_t*>(ByteArrayAddressOfElementAt(source->array(), sourceOffset)),
            reinterpret_cast<uint8_t*>(ByteArrayAddressOfElementAt(destination->array(), destinationOffset)), groups, urlSafe);
}
