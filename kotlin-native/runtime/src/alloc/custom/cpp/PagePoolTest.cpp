/*
 * Copyright 2010-2026 JetBrains s.r.o. Use of this source code is governed by the Apache 2.0 license
 * that can be found in the LICENSE file.
 */

#include "PagePool.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "gtest/gtest.h"

#include "concurrent/ScopedThread.hpp"

using namespace kotlin;
using alloc::PagePool;

namespace {

std::atomic<size_t> unmappedBytes = 0;

void unmap(void* ptr, size_t size) noexcept {
    unmappedBytes += size;
    free(ptr);
}

void* map(size_t size) {
    auto* result = aligned_alloc(4096, (size + 4095) / 4096 * 4096);
    memset(result, 42, size);
    return result;
}

bool isZeroed(void* ptr, size_t size) {
    auto* bytes = static_cast<uint8_t*>(ptr);
    return std::all_of(bytes, bytes + size, [](uint8_t byte) { return byte == 0; });
}

class PagePoolTest : public ::testing::Test {
public:
    PagePoolTest() { unmappedBytes = 0; }

    ~PagePoolTest() {
        pool.Trim();
        pool.Trim();
        EXPECT_EQ(pool.GetBytesForTests(), 0u);
    }

    PagePool pool{unmap};
};

constexpr size_t kSmall = PagePool::kSmallSize;
constexpr size_t kLarge = 1000 * 1000;

} // namespace

TEST_F(PagePoolTest, TakesWhatWasPut) {
    for (size_t size : {kSmall, kLarge}) {
        EXPECT_EQ(pool.TryTake(size), nullptr);
        auto* block = map(size);
        ASSERT_TRUE(pool.TryPut(block, size));
        EXPECT_EQ(pool.TryTake(size * 2), nullptr);
        EXPECT_EQ(pool.TryTake(size), block);
        EXPECT_TRUE(isZeroed(block, size));
        EXPECT_EQ(pool.TryTake(size), nullptr);
        free(block);
    }
    EXPECT_EQ(unmappedBytes, 0u);
}

TEST_F(PagePoolTest, SizesWithinTheSamePageMatch) {
    auto* block = map(kLarge);
    ASSERT_TRUE(pool.TryPut(block, kLarge));
    EXPECT_EQ(pool.TryTake(kLarge + 8), block);
    EXPECT_TRUE(isZeroed(block, kLarge + 8));
    free(block);
}

TEST_F(PagePoolTest, TrimUnmapsWhatWasNotNeeded) {
    for (size_t size : {kSmall, kLarge}) {
        unmappedBytes = 0;
        for (int i = 0; i < 3; ++i) ASSERT_TRUE(pool.TryPut(map(size), size));
        pool.Trim();
        // All of them are new.
        EXPECT_EQ(unmappedBytes, 0u);
        auto* block = pool.TryTake(size);
        ASSERT_NE(block, nullptr);
        ASSERT_TRUE(pool.TryPut(block, size));
        pool.Trim();
        EXPECT_GE(unmappedBytes, 2 * size);
        EXPECT_LT(unmappedBytes, 3 * size);
        // The one that was needed is still there.
        ASSERT_EQ(pool.TryTake(size), block);
        free(block);
    }
}

TEST_F(PagePoolTest, Limits) {
    std::vector<uint8_t> small(PagePool::kMinBytes - 1);
    EXPECT_FALSE(pool.TryPut(small.data(), small.size()));

    size_t count = 0;
    while (true) {
        auto* block = map(kSmall);
        if (!pool.TryPut(block, kSmall)) {
            free(block);
            break;
        }
        ++count;
    }
    EXPECT_EQ(count, PagePool::kMaxBytes / kSmall);
    EXPECT_EQ(pool.GetBytesForTests(), PagePool::kMaxBytes);
}

TEST_F(PagePoolTest, LimitOfLargeBlocks) {
    size_t size = PagePool::kMinBytes;
    // The oldest one.
    ASSERT_TRUE(pool.TryPut(map(size * 2), size * 2));
    for (size_t i = 1; i < PagePool::kMaxLargeBlocks; ++i) ASSERT_TRUE(pool.TryPut(map(size), size));
    EXPECT_EQ(unmappedBytes, 0u);
    auto* block = map(size);
    EXPECT_TRUE(pool.TryPut(block, size));
    EXPECT_EQ(unmappedBytes, size * 2);
    EXPECT_EQ(pool.TryTake(size * 2), nullptr);
    // The newest one.
    EXPECT_EQ(pool.TryTake(size), block);
    free(block);
}

TEST_F(PagePoolTest, Concurrent) {
    std::atomic<bool> done = false;
    {
        ScopedThread trimmer([&] {
            while (!done) pool.Trim();
        });
        std::vector<ScopedThread> threads;
        for (int thread = 0; thread < 4; ++thread) {
            threads.emplace_back([&, thread] {
                for (int i = 0; i < 2000; ++i) {
                    size_t size = (i + thread) % 2 ? kSmall : PagePool::kMinBytes * (1 + i % 3);
                    void* block = pool.TryTake(size);
                    if (block) {
                        // Nobody else has it.
                        EXPECT_TRUE(isZeroed(block, size));
                    } else {
                        block = map(size);
                    }
                    memset(block, thread + 1, size);
                    auto* bytes = static_cast<uint8_t*>(block);
                    EXPECT_TRUE(std::all_of(bytes, bytes + size, [=](uint8_t byte) { return byte == thread + 1; }));
                    if (!pool.TryPut(block, size)) free(block);
                }
            });
        }
        for (auto& thread : threads) thread.join();
        done = true;
    }
}
