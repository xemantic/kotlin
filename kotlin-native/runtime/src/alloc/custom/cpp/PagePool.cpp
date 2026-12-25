/*
 * Copyright 2010-2026 JetBrains s.r.o. Use of this source code is governed by the Apache 2.0 license
 * that can be found in the LICENSE file.
 */

#include "PagePool.hpp"

#include <algorithm>
#include <cstring>
#include <mutex>

using namespace kotlin;

namespace {

// Memory is mapped by pages, so sizes that differ only in the last one are interchangeable.
constexpr size_t roundToPages(size_t size) noexcept {
    constexpr size_t kPage = 4096;
    return (size + kPage - 1) & ~(kPage - 1);
}

} // namespace

void* alloc::PagePool::TryTake(size_t requestedSize) noexcept {
    if (requestedSize < kMinBytes || requestedSize > kMaxBytes) return nullptr;
    const size_t size = roundToPages(requestedSize);
    void* result = nullptr;
    {
        std::unique_lock guard(mutex_);
        if (size == kSmallSize) {
            if (!small_) return nullptr;
            result = small_;
            small_ = small_->next;
            --smallCount_;
            smallUnused_ = std::min(smallUnused_, smallCount_);
        } else {
            // The last ones were used most recently, so these are likely to be in the cache.
            size_t i = largeCount_;
            while (i > 0 && large_[i - 1].size != size) --i;
            if (i == 0) return nullptr;
            result = large_[i - 1].ptr;
            RemoveLarge(i - 1);
        }
        bytes_ -= size;
    }
    memset(result, 0, size);
    return result;
}

bool alloc::PagePool::TryPut(void* ptr, size_t requestedSize) noexcept {
    if (requestedSize < kMinBytes || requestedSize > kMaxBytes) return false;
    const size_t size = roundToPages(requestedSize);
    LargeBlock evicted{};
    {
        std::unique_lock guard(mutex_);
        if (size > kMaxBytes - bytes_) return false;
        if (size == kSmallSize) {
            small_ = new (ptr) SmallBlock{small_};
            ++smallCount_;
        } else {
            if (largeCount_ == kMaxLargeBlocks) {
                evicted = large_[0];
                bytes_ -= evicted.size;
                RemoveLarge(0);
            }
            large_[largeCount_++] = LargeBlock{ptr, size, false};
        }
        bytes_ += size;
    }
    if (evicted.ptr) unmap_(evicted.ptr, evicted.size);
    return true;
}

void alloc::PagePool::RemoveLarge(size_t index) noexcept {
    std::copy(large_.begin() + index + 1, large_.begin() + largeCount_, large_.begin() + index);
    --largeCount_;
}

void alloc::PagePool::Trim() noexcept {
    SmallBlock* unusedSmall = nullptr;
    std::array<LargeBlock, kMaxLargeBlocks> unusedLarge{};
    size_t unusedLargeCount = 0;
    {
        std::unique_lock guard(mutex_);
        // The first ones were used most recently, so these stay.
        SmallBlock** unused = &small_;
        for (size_t i = smallUnused_; i < smallCount_; ++i) unused = &(*unused)->next;
        unusedSmall = *unused;
        *unused = nullptr;
        smallCount_ -= smallUnused_;
        bytes_ -= smallUnused_ * kSmallSize;
        smallUnused_ = smallCount_;
        // New blocks are added to the end, so the old ones come first.
        while (unusedLargeCount < largeCount_ && large_[unusedLargeCount].old) {
            unusedLarge[unusedLargeCount] = large_[unusedLargeCount];
            bytes_ -= large_[unusedLargeCount].size;
            ++unusedLargeCount;
        }
        std::copy(large_.begin() + unusedLargeCount, large_.begin() + largeCount_, large_.begin());
        largeCount_ -= unusedLargeCount;
        for (size_t i = 0; i < largeCount_; ++i) large_[i].old = true;
    }
    // System calls are slow, so other threads must not wait for these.
    while (auto* block = unusedSmall) {
        unusedSmall = block->next;
        unmap_(block, kSmallSize);
    }
    for (size_t i = 0; i < unusedLargeCount; ++i) unmap_(unusedLarge[i].ptr, unusedLarge[i].size);
}

size_t alloc::PagePool::GetBytesForTests() noexcept {
    std::unique_lock guard(mutex_);
    return bytes_;
}
