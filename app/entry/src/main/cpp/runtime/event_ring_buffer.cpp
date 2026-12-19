#include "runtime/event_ring_buffer.h"

#include <algorithm>
#include <atomic>
#include <cstring>

namespace inotia4::runtime {
namespace {

uint16_t ClampToUint16(int32_t value) {
    return static_cast<uint16_t>(std::clamp(value, 0, 65535));
}

void WriteBigEndianU16(uint8_t* dst, uint16_t value) {
    dst[0] = static_cast<uint8_t>((value >> 8) & 0xFF);
    dst[1] = static_cast<uint8_t>(value & 0xFF);
}

int64_t NormalizeIndex(int64_t idx) {
    if (idx < 0 || idx >= kEventRingCapacity) {
        return 0;
    }
    return idx;
}

} // namespace

void ScaleScreenTouchToEventSpace(
    int32_t x,
    int32_t y,
    int32_t surfaceWidth,
    int32_t surfaceHeight,
    int32_t* outX,
    int32_t* outY) {
    int32_t scaledX = x;
    int32_t scaledY = y;
    if (surfaceWidth > 0) {
        const int64_t clampedX = std::clamp<int64_t>(x, 0, surfaceWidth);
        scaledX = static_cast<int32_t>(
            (clampedX * kEventCoordWidth + surfaceWidth / 2) / surfaceWidth);
        scaledX = std::clamp(scaledX, 0, kEventCoordWidth);
    }
    if (surfaceHeight > 0) {
        const int64_t clampedY = std::clamp<int64_t>(y, 0, surfaceHeight);
        scaledY = static_cast<int32_t>(
            (clampedY * kEventCoordHeight + surfaceHeight / 2) / surfaceHeight);
        scaledY = std::clamp(scaledY, 0, kEventCoordHeight);
    }
    if (outX != nullptr) {
        *outX = scaledX;
    }
    if (outY != nullptr) {
        *outY = scaledY;
    }
}

bool EventRingBuffer::Attach(void* metaBuf, size_t metaBytes, void* ringBuf, size_t ringBytes) {
    if (metaBuf == nullptr || ringBuf == nullptr ||
        metaBytes < kEventMetaBufferSize || ringBytes < kEventRingBufferSize) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    metaBuf_ = static_cast<uint8_t*>(metaBuf);
    ringBuf_ = static_cast<uint8_t*>(ringBuf);
    std::memset(metaBuf_, 0, kEventMetaBufferSize);
    std::memset(ringBuf_, 0, kEventRingBufferSize);
    return true;
}

void EventRingBuffer::Detach() {
    std::lock_guard<std::mutex> lock(mutex_);
    metaBuf_ = nullptr;
    ringBuf_ = nullptr;
}

bool EventRingBuffer::IsAttached() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return metaBuf_ != nullptr && ringBuf_ != nullptr;
}

int64_t EventRingBuffer::ReadMetaInt64Locked(size_t byteOffset) const {
    int64_t value = 0;
    std::memcpy(&value, metaBuf_ + byteOffset, sizeof(value));
    return value;
}

void EventRingBuffer::WriteMetaInt64Locked(size_t byteOffset, int64_t value) {
    std::memcpy(metaBuf_ + byteOffset, &value, sizeof(value));
}

bool EventRingBuffer::PushSlotLocked(
    uint16_t type,
    uint16_t arg1,
    uint16_t arg2,
    uint8_t arg3,
    uint8_t arg4) {
    if (metaBuf_ == nullptr || ringBuf_ == nullptr) {
        return false;
    }

    const int64_t writeIdx = NormalizeIndex(ReadMetaInt64Locked(0));
    const int64_t readIdx = NormalizeIndex(ReadMetaInt64Locked(8));
    const int64_t nextWrite = (writeIdx + 1) % kEventRingCapacity;
    if (nextWrite == readIdx) {
        return false;
    }

    uint8_t* slot = ringBuf_ + static_cast<size_t>(writeIdx) * kEventElementSize;
    WriteBigEndianU16(slot + 0, type);
    WriteBigEndianU16(slot + 2, arg1);
    WriteBigEndianU16(slot + 4, arg2);
    slot[6] = arg3;
    slot[7] = arg4;

    std::atomic_thread_fence(std::memory_order_release);
    WriteMetaInt64Locked(0, nextWrite);
    return true;
}

bool EventRingBuffer::PushTouchEvent(
    TouchAction action,
    int32_t x,
    int32_t y,
    uint8_t pointerId,
    uint8_t pointerCount) {
    std::lock_guard<std::mutex> lock(mutex_);
    return PushSlotLocked(
        static_cast<uint16_t>(action),
        ClampToUint16(x),
        ClampToUint16(y),
        pointerId,
        std::max<uint8_t>(pointerCount, 1));
}

bool EventRingBuffer::PushKeyEvent(KeyAction action, int32_t androidKeyCode) {
    std::lock_guard<std::mutex> lock(mutex_);
    return PushSlotLocked(
        static_cast<uint16_t>(action),
        ClampToUint16(androidKeyCode),
        0,
        0,
        0);
}

void EventRingBuffer::Clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (metaBuf_ == nullptr) {
        return;
    }
    WriteMetaInt64Locked(0, 0);
    WriteMetaInt64Locked(8, 0);
}

int32_t EventRingBuffer::PendingCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (metaBuf_ == nullptr) {
        return 0;
    }
    const int64_t writeIdx = NormalizeIndex(ReadMetaInt64Locked(0));
    const int64_t readIdx = NormalizeIndex(ReadMetaInt64Locked(8));
    const int64_t diff = (writeIdx - readIdx + kEventRingCapacity) % kEventRingCapacity;
    return static_cast<int32_t>(diff);
}

} // namespace inotia4::runtime
