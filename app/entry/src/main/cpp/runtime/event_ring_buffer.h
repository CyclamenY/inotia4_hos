#ifndef INOTIA4_RUNTIME_EVENT_RING_BUFFER_H_
#define INOTIA4_RUNTIME_EVENT_RING_BUFFER_H_

#include <cstddef>
#include <cstdint>
#include <mutex>

namespace inotia4::runtime {

// Exact layout verified against libgame.so `CEventHandler_nativeEventHandlerInitialize`
// and `jProcessEvent` (docs/loader_and_abi.md §4):
//   - metaBuf: 16 bytes -> two native-order int64_t values [writeIdx, readIdx]
//   - ringBuf: 256 * 8 = 2048 bytes -> big-endian uint16_t type, x, y + uint8_t pointerId, count
constexpr int32_t kEventRingCapacity = 256;
constexpr int32_t kEventElementSize = 8;
constexpr int32_t kEventCoordWidth = 480;
constexpr int32_t kEventCoordHeight = 320;
constexpr size_t kEventMetaBufferSize = 16;
constexpr size_t kEventRingBufferSize =
    static_cast<size_t>(kEventRingCapacity) * static_cast<size_t>(kEventElementSize);

// Scales raw surface pixel coordinates (0..surfaceWidth, 0..surfaceHeight) to
// the 480x320 normalized space expected by CEventHandler / handleCletEventImpl.
void ScaleScreenTouchToEventSpace(
    int32_t x,
    int32_t y,
    int32_t surfaceWidth,
    int32_t surfaceHeight,
    int32_t* outX,
    int32_t* outY);

enum class TouchAction : uint16_t {
    kDown = 1,
    kMove = 2,
    kUp = 3,
};

// Verified against libgame.so `handleCletEvent_MV`:
//   - 4096 (KEY_DOWN) / 4097 (KEY_UP) with Android KEYCODE_BACK (4) -> mapped to -16.
enum class KeyAction : uint16_t {
    kDown = 4096,
    kUp = 4097,
};

constexpr int32_t kAndroidKeyCodeBack = 4;

// Thread-safe producer for CEventHandler's DirectByteBuffer shared ring queue.
class EventRingBuffer {
public:
    EventRingBuffer() = default;

    bool Attach(void* metaBuf, size_t metaBytes, void* ringBuf, size_t ringBytes);
    void Detach();
    bool IsAttached() const;

    bool PushTouchEvent(
        TouchAction action,
        int32_t x,
        int32_t y,
        uint8_t pointerId,
        uint8_t pointerCount);

    bool PushKeyEvent(KeyAction action, int32_t androidKeyCode);

    void Clear();
    int32_t PendingCount() const;

private:
    bool PushSlotLocked(
        uint16_t type,
        uint16_t arg1,
        uint16_t arg2,
        uint8_t arg3,
        uint8_t arg4);
    int64_t ReadMetaInt64Locked(size_t byteOffset) const;
    void WriteMetaInt64Locked(size_t byteOffset, int64_t value);

    mutable std::mutex mutex_;
    uint8_t* metaBuf_ = nullptr;
    uint8_t* ringBuf_ = nullptr;
};

} // namespace inotia4::runtime

#endif // INOTIA4_RUNTIME_EVENT_RING_BUFFER_H_
