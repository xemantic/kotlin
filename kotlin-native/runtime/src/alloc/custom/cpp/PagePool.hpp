/*
 * Copyright 2010-2026 JetBrains s.r.o. Use of this source code is governed by the Apache 2.0 license
 * that can be found in the LICENSE file.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <new>

#include "Utils.hpp"
#include "concurrent/Mutex.hpp"

namespace kotlin::alloc {

// Keeps memory that the heap has freed, to give it back to the heap later. Getting it from the OS instead takes a system call,
// and the kernel has to find, map and clear every page of it.
//
// What the heap has not needed between two calls of `Trim()` is returned to the OS by the second one.
class PagePool : private Pinned {
public:
    using Unmap = void (*)(void* ptr, size_t size) noexcept;

    // The size of `FixedBlockPage` and `NextFitPage`. Any number of these is kept, up to `kMaxBytes` in total.
    static constexpr size_t kSmallSize = 256 * 1024;
    // The number of blocks of other sizes that are kept. The oldest one makes room for a new one.
    static constexpr size_t kMaxLargeBlocks = 64;
    // Smaller blocks are not worth it.
    static constexpr size_t kMinBytes = 64 * 1024;
    static constexpr size_t kMaxBytes = 256 * 1024 * 1024;

    explicit constexpr PagePool(Unmap unmap) noexcept : unmap_(unmap) {}

    // Returns a zeroed block, or null if there is none of this size.
    void* TryTake(size_t size) noexcept;

    // Returns `false` if the block is not kept, and is to be returned to the OS by the caller.
    bool TryPut(void* ptr, size_t size) noexcept;

    // Must not be called by several threads at once.
    void Trim() noexcept;

    size_t GetBytesForTests() noexcept;

private:
    // Lives at the start of a small block.
    struct SmallBlock {
        SmallBlock* next;
    };

    struct LargeBlock {
        void* ptr = nullptr;
        size_t size = 0;
        // Was here during the last `Trim()`.
        bool old = false;
    };

    void RemoveLarge(size_t index) noexcept;

    const Unmap unmap_;
    SpinLock mutex_;
    SmallBlock* small_ = nullptr;
    size_t smallCount_ = 0;
    // The least `smallCount_` since the last `Trim()`: this many blocks were not needed.
    size_t smallUnused_ = 0;
    // The first `largeCount_` ones, from the oldest to the newest.
    std::array<LargeBlock, kMaxLargeBlocks> large_{};
    size_t largeCount_ = 0;
    size_t bytes_ = 0;
};

} // namespace kotlin::alloc
