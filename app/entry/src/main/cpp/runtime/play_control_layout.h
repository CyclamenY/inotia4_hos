#ifndef INOTIA4_RUNTIME_PLAY_CONTROL_LAYOUT_H_
#define INOTIA4_RUNTIME_PLAY_CONTROL_LAYOUT_H_

#include <cstdint>
#include <unordered_map>

#include "bridge/jni_bridge/jni_entry_wrappers.h"

namespace inotia4::runtime {

// Exact AArch64 ABI layout of libgame.so's ControlObject rect returned by
// ControlObject_GetRelativeRect (32 bytes at object offset +24).
struct ControlRect {
    int64_t x = 0;
    int64_t y = 0;
    int64_t width = 0;
    int64_t height = 0;
};

enum class PlayControlLayoutPreset : int32_t {
    kOffset = 0,
    kGenshinArc = 1,
};

struct PlayControlOffsets {
    float sideRatio = 0.0f;  // [0, 0.25] fraction of logical screen width moved inward
    float liftRatio = 0.0f;  // [0, 0.30] fraction of logical screen height moved upward
    PlayControlLayoutPreset preset = PlayControlLayoutPreset::kOffset;
};

inline constexpr float kMaxPlayControlSideRatio = 0.25f;
inline constexpr float kMaxPlayControlLiftRatio = 0.30f;

PlayControlOffsets ClampPlayControlOffsets(const PlayControlOffsets& offsets);

struct PlayControlApi {
    using GetRootFn = void* (*)();
    using GetCountFn = int (*)(void* parent);
    using GetChildFn = void* (*)(void* parent, int index);
    using GetIdFn = int64_t (*)(void* obj);
    using GetRelativeRectFn = ControlRect (*)(void* obj);
    using SetRectFn = ControlRect (*)(void* obj, int64_t x, int64_t y, int64_t width, int64_t height);
    using GetScreenDimFn = int (*)();

    GetRootFn getUiRoot = nullptr;
    GetRootFn getVirtualKeyRoot = nullptr;
    GetCountFn getCount = nullptr;
    GetChildFn getChild = nullptr;
    GetIdFn getId = nullptr;
    GetRelativeRectFn getRelativeRect = nullptr;
    SetRectFn setRect = nullptr;
    GetScreenDimFn getScreenWidth = nullptr;
    GetScreenDimFn getScreenHeight = nullptr;

    bool IsBound() const;
};

PlayControlApi BindPlayControlApi(const bridge::jni_bridge::SymbolLookupFn& symbolLookup);

// Shifts only gameplay HUD controls (D-pad, action/attack button, swap button,
// and 6 skill/item shortcut slots) via libgame.so's exported ControlObject API.
// Cutscene/menu controls (such as SKIP in InputLayer_GetMenu) are never modified.
class PlayControlLayoutApplier {
public:
    bool Bind(const bridge::jni_bridge::SymbolLookupFn& symbolLookup);
    void SetApi(const PlayControlApi& api);
    void Reset();

    // Applies offsets relative to each control's unshifted base position.
    // Safe to call repeatedly: detects external relayouts / pointer reuse automatically.
    size_t Apply(const PlayControlOffsets& offsets);

private:
    struct AppliedEntry {
        int64_t lastX = 0;
        int64_t lastY = 0;
        int64_t lastDx = 0;
        int64_t lastDy = 0;
        uint64_t seenGeneration = 0;
    };

    bool ApplyToControl(void* obj, int64_t dx, int64_t dy, uint64_t generation);
    bool ApplyToControlCenter(
        void* obj,
        int64_t targetCenterX,
        int64_t targetCenterY,
        int screenW,
        int screenH,
        uint64_t generation);
    ControlRect ResolveBaseRect(void* obj, const ControlRect& cur) const;
    void PruneStaleEntries(uint64_t generation);

    PlayControlApi api_{};
    std::unordered_map<void*, AppliedEntry> applied_{};
    uint64_t generation_ = 0;
};

} // namespace inotia4::runtime

#endif // INOTIA4_RUNTIME_PLAY_CONTROL_LAYOUT_H_
