/*
 * Copyright 2010-2026 JetBrains s.r.o. Use of this source code is governed by the Apache 2.0 license
 * that can be found in the LICENSE file.
 */

#include "base64/Base64.h"

#include <cctype>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "gmock/gmock.h"
#include "gtest/gtest.h"

using namespace kotlin;

namespace {

constexpr int32_t kMaxGroups = 100;
constexpr uint8_t kUntouched = 0xA5;

std::vector<uint8_t> randomBytes(size_t size, uint32_t seed) {
    std::mt19937 random(seed);
    std::vector<uint8_t> result(size);
    for (auto& byte : result) byte = random();
    return result;
}

} // namespace

TEST(Base64Test, KnownSymbols) {
    // All 64 values in order.
    std::vector<uint8_t> bytes;
    for (int i = 0; i < 64; i += 4) {
        int bits = (i << 18) | ((i + 1) << 12) | ((i + 2) << 6) | (i + 3);
        bytes.insert(bytes.end(), {static_cast<uint8_t>(bits >> 16), static_cast<uint8_t>(bits >> 8), static_cast<uint8_t>(bits)});
    }
    std::string symbols(64, ' ');
    base64::encodeGroups(bytes.data(), reinterpret_cast<uint8_t*>(symbols.data()), 16, false);
    EXPECT_EQ(symbols, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/");
    base64::encodeGroups(bytes.data(), reinterpret_cast<uint8_t*>(symbols.data()), 16, true);
    EXPECT_EQ(symbols, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_");
}

TEST(Base64Test, EachNumberOfGroups) {
    for (bool urlSafe : {false, true}) {
        for (int32_t groups = 0; groups <= kMaxGroups; ++groups) {
            // Exact sizes let the address sanitizer find accesses outside.
            auto bytes = randomBytes(3 * groups, groups);
            std::vector<uint8_t> expected(4 * groups), symbols(4 * groups + 32, kUntouched), decoded(3 * groups + 32, kUntouched);
            base64::encodeGroupsScalar(bytes.data(), expected.data(), groups, urlSafe);
            base64::encodeGroups(bytes.data(), symbols.data(), groups, urlSafe);
            expected.resize(symbols.size(), kUntouched);
            ASSERT_EQ(symbols, expected) << groups;

            symbols.resize(4 * groups);
            symbols.shrink_to_fit();
            ASSERT_EQ(base64::decodeGroups(symbols.data(), decoded.data(), groups, urlSafe), groups);
            bytes.resize(decoded.size(), kUntouched);
            ASSERT_EQ(decoded, bytes) << groups;
        }
    }
}

TEST(Base64Test, EachSymbolAtEachPosition) {
    constexpr int32_t groups = 40;
    for (bool urlSafe : {false, true}) {
        auto bytes = randomBytes(3 * groups, 1);
        std::vector<uint8_t> symbols(4 * groups);
        base64::encodeGroupsScalar(bytes.data(), symbols.data(), groups, urlSafe);
        for (int position = 0; position < 4 * groups; ++position) {
            for (int symbol = 0; symbol < 256; ++symbol) {
                auto changed = symbols;
                changed[position] = symbol;
                std::vector<uint8_t> expected(3 * groups, kUntouched), actual(3 * groups, kUntouched);
                int32_t expectedGroups = base64::decodeGroupsScalar(changed.data(), expected.data(), groups, urlSafe);
                bool isValid = symbol < 128 && (std::isalnum(symbol) || std::strchr(urlSafe ? "-_" : "+/", symbol)) && symbol != 0;
                ASSERT_EQ(expectedGroups, isValid ? groups : position / 4);
                ASSERT_EQ(base64::decodeGroups(changed.data(), actual.data(), groups, urlSafe), expectedGroups);
                ASSERT_EQ(actual, expected) << position << " " << symbol;
            }
        }
    }
}
