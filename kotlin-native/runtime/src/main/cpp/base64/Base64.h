/*
 * Copyright 2010-2026 JetBrains s.r.o. Use of this source code is governed by the Apache 2.0 license
 * that can be found in the LICENSE file.
 */

#ifndef RUNTIME_BASE64_H
#define RUNTIME_BASE64_H

#include <cstdint>

namespace kotlin::base64 {

// Encodes `groups` groups of 3 bytes as 4 symbols each. Doesn't access anything outside of these groups.
void encodeGroups(const uint8_t* source, uint8_t* destination, int32_t groups, bool urlSafe) noexcept;

// Decodes up to `groups` groups of 4 symbols to 3 bytes each, and stops at the first group with anything outside of the alphabet.
// Returns the number of decoded groups. Doesn't write anything after their bytes.
int32_t decodeGroups(const uint8_t* source, uint8_t* destination, int32_t groups, bool urlSafe) noexcept;

// The same without vector instructions.
void encodeGroupsScalar(const uint8_t* source, uint8_t* destination, int32_t groups, bool urlSafe) noexcept;
int32_t decodeGroupsScalar(const uint8_t* source, uint8_t* destination, int32_t groups, bool urlSafe) noexcept;

} // namespace kotlin::base64

#endif // RUNTIME_BASE64_H
