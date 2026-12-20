#include "runtime/play_control_layout.h"

#include <algorithm>
#include <cmath>

namespace inotia4::runtime {
namespace {

float ClampFiniteRatio(float value, float maxValue) {
    if (!std::isfinite(value) || value <= 0.0f) {
        return 0.0f;
    }
    return std::min(value, maxValue);
}

// Verified against UIPlay_Create (0x16d090..0x16d7cc) in libgame.so v1.4.2:
//   InputLayer_GetVirtualKey():
//     Left D-pad group: 21 (pad), 22 (outer ring), 30..33 (directional zones)
//     Right action button: 20
//   InputLayer_GetUI():
//     Right swap button: 7
//     Right skill/item shortcut slots: 8..13
bool IsLeftDpadVirtualKeyId(int64_t id) {
    return id == 21 || id == 22 || (id >= 30 && id <= 33);
}

bool IsRightActionVirtualKeyId(int64_t id) {
    return id == 20;
}

bool IsRightShortcutUiId(int64_t id) {
    return id >= 7 && id <= 13;
}

template <typename Fn>
Fn LookupFn(const bridge::jni_bridge::SymbolLookupFn& lookup, const char* symbolName) {
    if (!lookup) {
        return nullptr;
    }
    return reinterpret_cast<Fn>(lookup(symbolName));
}

} // namespace

PlayControlOffsets ClampPlayControlOffsets(const PlayControlOffsets& offsets) {
    return PlayControlOffsets{
        ClampFiniteRatio(offsets.sideRatio, kMaxPlayControlSideRatio),
        ClampFiniteRatio(offsets.liftRatio, kMaxPlayControlLiftRatio),
    };
}

bool PlayControlApi::IsBound() const {
    return getUiRoot != nullptr &&
           getVirtualKeyRoot != nullptr &&
           getCount != nullptr &&
           getChild != nullptr &&
           getId != nullptr &&
           getRelativeRect != nullptr &&
           setRect != nullptr &&
           getScreenWidth != nullptr &&
           getScreenHeight != nullptr;
}

PlayControlApi BindPlayControlApi(const bridge::jni_bridge::SymbolLookupFn& symbolLookup) {
    PlayControlApi api;
    api.getUiRoot = LookupFn<PlayControlApi::GetRootFn>(symbolLookup, "InputLayer_GetUI");
    api.getVirtualKeyRoot =
        LookupFn<PlayControlApi::GetRootFn>(symbolLookup, "InputLayer_GetVirtualKey");
    api.getCount = LookupFn<PlayControlApi::GetCountFn>(symbolLookup, "ControlObject_GetCount");
    api.getChild = LookupFn<PlayControlApi::GetChildFn>(symbolLookup, "ControlObject_GetChild");
    api.getId = LookupFn<PlayControlApi::GetIdFn>(symbolLookup, "ControlObject_GetID");
    api.getRelativeRect =
        LookupFn<PlayControlApi::GetRelativeRectFn>(symbolLookup, "ControlObject_GetRelativeRect");
    api.setRect = LookupFn<PlayControlApi::SetRectFn>(symbolLookup, "ControlObject_SetRect");
    api.getScreenWidth =
        LookupFn<PlayControlApi::GetScreenDimFn>(symbolLookup, "SGL_GetScreenWidth");
    api.getScreenHeight =
        LookupFn<PlayControlApi::GetScreenDimFn>(symbolLookup, "SGL_GetScreenHeight");
    return api;
}

bool PlayControlLayoutApplier::Bind(const bridge::jni_bridge::SymbolLookupFn& symbolLookup) {
    api_ = BindPlayControlApi(symbolLookup);
    applied_.clear();
    generation_ = 0;
    return api_.IsBound();
}

void PlayControlLayoutApplier::SetApi(const PlayControlApi& api) {
    api_ = api;
    applied_.clear();
    generation_ = 0;
}

void PlayControlLayoutApplier::Reset() {
    api_ = PlayControlApi{};
    applied_.clear();
    generation_ = 0;
}

bool PlayControlLayoutApplier::ApplyToControl(
    void* obj,
    int64_t dx,
    int64_t dy,
    uint64_t generation) {
    const ControlRect cur = api_.getRelativeRect(obj);
    if (cur.width <= 0 || cur.height <= 0) {
        return false;
    }

    int64_t baseX = cur.x;
    int64_t baseY = cur.y;
    auto it = applied_.find(obj);
    if (it != applied_.end() &&
        it->second.lastX == cur.x &&
        it->second.lastY == cur.y) {
        baseX = cur.x - it->second.lastDx;
        baseY = cur.y - it->second.lastDy;
    }

    const int64_t targetX = baseX + dx;
    const int64_t targetY = baseY + dy;
    if (targetX != cur.x || targetY != cur.y) {
        api_.setRect(obj, targetX, targetY, cur.width, cur.height);
    }

    applied_[obj] = AppliedEntry{targetX, targetY, dx, dy, generation};
    return true;
}

void PlayControlLayoutApplier::PruneStaleEntries(uint64_t generation) {
    for (auto it = applied_.begin(); it != applied_.end();) {
        if (it->second.seenGeneration != generation) {
            it = applied_.erase(it);
        } else {
            ++it;
        }
    }
}

size_t PlayControlLayoutApplier::Apply(const PlayControlOffsets& offsets) {
    if (!api_.IsBound()) {
        return 0;
    }

    const PlayControlOffsets clamped = ClampPlayControlOffsets(offsets);
    // Avoid touching any game control when offsets are zero and nothing was previously shifted.
    if (clamped.sideRatio == 0.0f && clamped.liftRatio == 0.0f && applied_.empty()) {
        return 0;
    }

    const int screenW = api_.getScreenWidth();
    const int screenH = api_.getScreenHeight();
    if (screenW <= 0 || screenH <= 0) {
        return 0;
    }

    const int64_t sideShift = static_cast<int64_t>(std::llround(screenW * clamped.sideRatio));
    const int64_t liftShift = static_cast<int64_t>(std::llround(screenH * clamped.liftRatio));
    const uint64_t gen = ++generation_;
    size_t updatedCount = 0;

    auto visitRoot = [&](void* root, bool isVirtualKeyRoot) {
        if (root == nullptr) {
            return;
        }
        const int count = api_.getCount(root);
        for (int i = 0; i < count; ++i) {
            void* child = api_.getChild(root, i);
            if (child == nullptr) {
                continue;
            }
            const int64_t id = api_.getId(child);
            int64_t dx = 0;
            int64_t dy = 0;
            if (isVirtualKeyRoot) {
                if (IsLeftDpadVirtualKeyId(id)) {
                    dx = sideShift;
                    dy = -liftShift;
                } else if (IsRightActionVirtualKeyId(id)) {
                    dx = -sideShift;
                    dy = -liftShift;
                } else {
                    continue;
                }
            } else {
                if (IsRightShortcutUiId(id)) {
                    dx = -sideShift;
                    dy = -liftShift;
                } else {
                    continue;
                }
            }
            if (ApplyToControl(child, dx, dy, gen)) {
                ++updatedCount;
            }
        }
    };

    visitRoot(api_.getVirtualKeyRoot(), true);
    visitRoot(api_.getUiRoot(), false);
    PruneStaleEntries(gen);
    return updatedCount;
}

} // namespace inotia4::runtime
