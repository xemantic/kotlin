/*
 * Copyright 2022 JetBrains s.r.o. Use of this source code is governed by the Apache 2.0 license
 * that can be found in the LICENSE file.
 */

#include "GCApi.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>

#ifndef KONAN_WINDOWS
#include <sys/mman.h>
#endif

// Remove after bootstrap brings KONAN_APPLE
#ifndef KONAN_APPLE
#define KONAN_APPLE (KONAN_OSX | KONAN_IOS | KONAN_TVOS | KONAN_WATCHOS)
#endif

#if KONAN_APPLE
#include <mach/vm_statistics.h>
#endif

#include "CompilerConstants.hpp"
#include "CustomAllocator.hpp"
#include "CustomLogging.hpp"
#include "HeapReservation.hpp"
#include "mm/ExtraObjectData.hpp"
#include "FinalizerHooks.hpp"
#include "gc/GC.hpp"
#include "gc/GCStatistics.hpp"
#include "KAssert.h"
#include "Memory.h"
#include "PagePool.hpp"

namespace {
std::atomic<size_t> allocatedBytesCounter;

void unmap(void* ptr, size_t size) noexcept {
#if KONAN_WINDOWS
    RuntimeFail("mmap is not available on mingw");
#else
    auto result = munmap(ptr, size);
    RuntimeAssert(result == 0, "Failed to munmap: %s", strerror(errno));
#endif
}

#if KONAN_LINUX
// Only for Linux, where new memory is populated by `mmap`.
[[clang::require_constant_initialization]] kotlin::alloc::PagePool pagePool{unmap};

// The heap of some programs grows and shrinks over many GC epochs, which can take just milliseconds. So what counts is
// that memory was not needed for this long, and not that it was not needed for an epoch.
constexpr auto kMinTrimInterval = std::chrono::seconds(1);
std::atomic<int64_t> lastTrimNanoseconds = 0;
#endif

} // namespace

bool kotlin::alloc::ObjectSweepTraits::trySweepElement(uint8_t* object, FinalizerQueue& finalizerQueue, ObjectSweepTraits::GCSweepScope& gcHandle) noexcept {
    auto* heapObject = reinterpret_cast<CustomHeapObject*>(object);
    auto size = CustomAllocator::GetAllocatedHeapSize(heapObject->object());
    if (gc::tryResetMark(heapObject->heapHeader())) {
        CustomAllocDebug("SweepObject(%p): still alive", heapObject);
        gcHandle.addKeptObject(size);
        return false;
    }
    auto* extraObject = mm::ExtraObjectData::Get(heapObject->object());
    if (extraObject) {
        if (!extraObject->getFlag(mm::ExtraObjectData::FLAGS_IN_FINALIZER_QUEUE)) {
            CustomAllocDebug("SweepObject(%p): needs to be finalized, extraObject at %p", heapObject, extraObject);
            extraObject->setFlag(mm::ExtraObjectData::FLAGS_IN_FINALIZER_QUEUE);
            extraObject->ClearRegularWeakReferenceImpl();
            CustomAllocDebug("SweepObject: fromExtraObject(%p) = %p", extraObject, ExtraObjectCell::fromExtraObject(extraObject));
            auto* cell = ExtraObjectCell::fromExtraObject(extraObject);
            if (compiler::objcDisposeOnMain() && extraObject->getFlag(mm::ExtraObjectData::FLAGS_RELEASE_ON_MAIN_QUEUE)) {
                finalizerQueue.mainThread.Push(cell);
            } else {
                finalizerQueue.regular.Push(cell);
            }
            if (HasFinalizersDataInObject(heapObject->object())) {
                // The object must survive until the finalizers for it are finished.
                gcHandle.addMarkedObject();
                gcHandle.addKeptObject(size);
                return false;
            }
            // The object has a finalizer, but all the data for it resides in `ExtraObjectData`. So, detach the object from it, and free it.
            extraObject->UnlinkFromBaseObject();
            CustomAllocDebug("SweepObject(%p): can be reclaimed", heapObject);
            gcHandle.addSweptObject();
            return true;
        }
        if (!extraObject->getFlag(mm::ExtraObjectData::FLAGS_FINALIZED)) {
            CustomAllocDebug("SweepObject(%p): already waiting to be finalized", heapObject);
            gcHandle.addMarkedObject();
            gcHandle.addKeptObject(size);
            return false;
        }
        extraObject->UnlinkFromBaseObject();
        extraObject->setFlag(mm::ExtraObjectData::FLAGS_SWEEPABLE);
    }
    CustomAllocDebug("SweepObject(%p): can be reclaimed", heapObject);
    gcHandle.addSweptObject();
    return true;
}

kotlin::alloc::AllocationSize kotlin::alloc::ObjectSweepTraits::elementSize(uint8_t* data) {
    auto* object = reinterpret_cast<kotlin::alloc::CustomHeapObject*>(data)->object();
    return AllocationSize::bytesAtLeast(CustomAllocator::GetAllocatedHeapSize(object));
}

bool kotlin::alloc::ExtraDataSweepTraits::trySweepElement(uint8_t* element, FinalizerQueue&, ExtraDataSweepTraits::GCSweepScope& gcHandle) noexcept {
    auto* extraObject = (reinterpret_cast<ExtraObjectCell*>(element))->Data();
    if (extraObject->getFlag(mm::ExtraObjectData::FLAGS_SWEEPABLE)) {
        gcHandle.addSweptObject();
        CustomAllocDebug("SweepExtraObject(%p): can be reclaimed", extraObject);
        return true;
    }
    gcHandle.addKeptObject(sizeof(mm::ExtraObjectData));
    CustomAllocDebug("SweepExtraObject(%p): is still needed", extraObject);
    return false;
}

kotlin::alloc::AllocationSize kotlin::alloc::ExtraDataSweepTraits::elementSize(uint8_t*) {
    return ExtraObjectCell::size();
}

// Anonymous mmap on macOS uses the file descriptor argument for a memory tag.
int kotlin::alloc::mmapFileDescriptor() noexcept {
#if KONAN_APPLE
    auto tag = compiler::mmapTag();
    return tag ? VM_MAKE_TAG(tag) : -1;
#else
    return -1;
#endif
}

void* kotlin::alloc::SafeAlloc(uint64_t size) noexcept {
    if (size > std::numeric_limits<size_t>::max()) {
        konan::consoleErrorf("Out of memory trying to allocate %" PRIu64 " bytes. Aborting.\n", size);
        std::abort();
    }
    void* memory;
    bool error;
    if (kotlin::compiler::compressedRefs()) {
        memory = HeapReservation::instance().allocate(size);
        error = false;
    } else if (kotlin::compiler::disableMmap()) {
        memory = calloc(size, 1);
        error = memory == nullptr;
    } else {
#if KONAN_WINDOWS
        RuntimeFail("mmap is not available on mingw");
#elif KONAN_LINUX
        memory = pagePool.TryTake(size);
        if (!memory) {
            memory = mmap(nullptr, size, PROT_WRITE | PROT_READ, MAP_ANONYMOUS | MAP_PRIVATE | MAP_NORESERVE | MAP_POPULATE, -1, 0);
        }
        error = memory == MAP_FAILED;
#elif KONAN_APPLE
        memory = mmap(nullptr, size, PROT_WRITE | PROT_READ, MAP_ANONYMOUS | MAP_PRIVATE, mmapFileDescriptor(), 0);
        error = memory == MAP_FAILED;
#else
        memory = mmap(nullptr, size, PROT_WRITE | PROT_READ, MAP_ANONYMOUS | MAP_PRIVATE | MAP_NORESERVE, -1, 0);
        error = memory == MAP_FAILED;
#endif
    }
    if (error) {
        konan::consoleErrorf("Out of memory trying to allocate %" PRIu64 " bytes: %s. Aborting.\n", size, strerror(errno));
        std::abort();
    }
    allocatedBytesCounter.fetch_add(static_cast<size_t>(size), std::memory_order_relaxed);
    CustomAllocDebug("SafeAlloc(%zu) = %p", static_cast<size_t>(size), memory);
    return memory;
}

void kotlin::alloc::Free(void* ptr, size_t size) noexcept {
    CustomAllocDebug("Free(%p, %zu)", ptr, size);
    if (kotlin::compiler::compressedRefs()) {
        HeapReservation::instance().free(ptr, size);
    } else if (kotlin::compiler::disableMmap()) {
        free(ptr);
    } else {
#if KONAN_LINUX
        if (!pagePool.TryPut(ptr, size))
#endif
        unmap(ptr, size);
    }
    allocatedBytesCounter.fetch_sub(static_cast<size_t>(size), std::memory_order_relaxed);
}

void kotlin::alloc::ReleaseUnusedMemory() noexcept {
#if KONAN_LINUX
    auto now = std::chrono::nanoseconds(std::chrono::steady_clock::now().time_since_epoch()).count();
    auto last = lastTrimNanoseconds.load(std::memory_order_relaxed);
    if (now - last < std::chrono::nanoseconds(kMinTrimInterval).count()) return;
    // Only one thread is to trim.
    if (!lastTrimNanoseconds.compare_exchange_strong(last, now, std::memory_order_relaxed)) return;
    pagePool.Trim();
#endif
}

size_t kotlin::alloc::GetAllocatedBytes() noexcept {
    return allocatedBytesCounter.load(std::memory_order_relaxed);
}
