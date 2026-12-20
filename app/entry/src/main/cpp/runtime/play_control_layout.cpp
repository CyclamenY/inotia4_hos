#include "runtime/play_control_layout.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace inotia4::runtime {
namespace {

constexpr double kPi = 3.14159265358979323846;

// General screen-size-derived ergonomic Arc layout (zero device/resolution hardcoding).
// Anchored to both the centered 3:2 world edge E = max(0, (W - 1.5*H) / 2) and physical
// bezel/thumb-reach bounds scaled by logical screen height H:
//   - Left D-pad center edgeX = clamp(E + 0.066*H, 0.20*H, 0.48*H)
//   - Left D-pad center y     = H - 0.238*H
//   - Right Attack edgeX      = clamp(E + 0.119*H, 0.23*H, 0.48*H)
//   - Right Attack center y   = H - 0.340*H
//   - 6 shortcut slots (IDs 8..13) on a uniform circular arc (r = 0.268*H, 32° step)
//   - Swap button (ID 7) aligned above the upper end of the arc
constexpr double kWorldAspect = 1.5;
constexpr double kArcDpadEdgeOffsetFromWorld = 0.066;
constexpr double kArcDpadMinEdgeRatio = 0.200;
constexpr double kArcDpadBottomRatio = 0.238;
constexpr double kArcAttackEdgeOffsetFromWorld = 0.119;
constexpr double kArcAttackMinEdgeRatio = 0.230;
constexpr double kArcAttackBottomRatio = 0.340;
constexpr double kArcMaxThumbReachRatio = 0.480;
constexpr double kArcRadiusHeightRatio = 0.268;
constexpr std::array<double, 6> kArcSlotAnglesDeg = {
    130.0, 98.0, 66.0, 34.0, 2.0, -30.0
};
constexpr double kArcSwapOffsetXHeightRatio = 0.035;
constexpr double kArcSwapOffsetYHeightRatio = -0.172;
constexpr int64_t kArcEdgePadding = 4;

int64_t ClampCenter(int64_t center, int64_t dim, int screenDim) {
    const int64_t half = dim / 2;
    const int64_t minCenter = half + kArcEdgePadding;
    const int64_t maxCenter = static_cast<int64_t>(screenDim) - half - kArcEdgePadding;
    if (minCenter > maxCenter) {
        return static_cast<int64_t>(screenDim) / 2;
    }
    return std::clamp(center, minCenter, maxCenter);
}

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
    const auto preset = (offsets.preset == PlayControlLayoutPreset::kGenshinArc)
                            ? PlayControlLayoutPreset::kGenshinArc
                            : PlayControlLayoutPreset::kOffset;
    return PlayControlOffsets{
        ClampFiniteRatio(offsets.sideRatio, kMaxPlayControlSideRatio),
        ClampFiniteRatio(offsets.liftRatio, kMaxPlayControlLiftRatio),
        preset,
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

ControlRect PlayControlLayoutApplier::ResolveBaseRect(
    void* obj,
    const ControlRect& cur) const {
    auto it = applied_.find(obj);
    if (it != applied_.end() &&
        it->second.lastX == cur.x &&
        it->second.lastY == cur.y) {
        return ControlRect{
            cur.x - it->second.lastDx,
            cur.y - it->second.lastDy,
            cur.width,
            cur.height,
        };
    }
    return cur;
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

    const ControlRect base = ResolveBaseRect(obj, cur);
    const int64_t targetX = base.x + dx;
    const int64_t targetY = base.y + dy;
    if (targetX != cur.x || targetY != cur.y) {
        api_.setRect(obj, targetX, targetY, cur.width, cur.height);
    }

    applied_[obj] = AppliedEntry{targetX, targetY, dx, dy, generation};
    return true;
}

bool PlayControlLayoutApplier::ApplyToControlCenter(
    void* obj,
    int64_t targetCenterX,
    int64_t targetCenterY,
    int screenW,
    int screenH,
    uint64_t generation) {
    const ControlRect cur = api_.getRelativeRect(obj);
    if (cur.width <= 0 || cur.height <= 0) {
        return false;
    }
    const ControlRect base = ResolveBaseRect(obj, cur);
    const int64_t clampedX = ClampCenter(targetCenterX, cur.width, screenW);
    const int64_t clampedY = ClampCenter(targetCenterY, cur.height, screenH);
    const int64_t targetX = clampedX - cur.width / 2;
    const int64_t targetY = clampedY - cur.height / 2;
    const int64_t dx = targetX - base.x;
    const int64_t dy = targetY - base.y;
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
    if (clamped.preset == PlayControlLayoutPreset::kOffset &&
        clamped.sideRatio == 0.0f &&
        clamped.liftRatio == 0.0f &&
        applied_.empty()) {
        return 0;
    }

    const int screenW = api_.getScreenWidth();
    const int screenH = api_.getScreenHeight();
    if (screenW <= 0 || screenH <= 0) {
        return 0;
    }

    const uint64_t gen = ++generation_;
    size_t updatedCount = 0;

    if (clamped.preset == PlayControlLayoutPreset::kGenshinArc) {
        void* vkRoot = api_.getVirtualKeyRoot();
        void* uiRoot = api_.getUiRoot();
        std::vector<void*> dpadGroup;
        void* dpadMain = nullptr;
        void* attackBtn = nullptr;
        if (vkRoot != nullptr) {
            const int count = api_.getCount(vkRoot);
            for (int i = 0; i < count; ++i) {
                void* child = api_.getChild(vkRoot, i);
                if (child == nullptr) {
                    continue;
                }
                const int64_t id = api_.getId(child);
                if (IsLeftDpadVirtualKeyId(id)) {
                    dpadGroup.push_back(child);
                    if (id == 21) {
                        dpadMain = child;
                    }
                } else if (IsRightActionVirtualKeyId(id)) {
                    attackBtn = child;
                }
            }
        }

        const double w = static_cast<double>(screenW);
        const double h = static_cast<double>(screenH);
        const double worldEdgeX = std::max(0.0, (w - h * kWorldAspect) * 0.5);
        const double maxEdgeX = h * kArcMaxThumbReachRatio;
        const double dpadEdgeX = std::clamp(
            worldEdgeX + h * kArcDpadEdgeOffsetFromWorld,
            h * kArcDpadMinEdgeRatio,
            maxEdgeX);
        const double atkEdgeX = std::clamp(
            worldEdgeX + h * kArcAttackEdgeOffsetFromWorld,
            h * kArcAttackMinEdgeRatio,
            maxEdgeX);

        if (dpadMain != nullptr) {
            const ControlRect cur = api_.getRelativeRect(dpadMain);
            if (cur.width > 0 && cur.height > 0) {
                const ControlRect base = ResolveBaseRect(dpadMain, cur);
                const int64_t targetCenterX = ClampCenter(
                    static_cast<int64_t>(std::llround(dpadEdgeX)),
                    cur.width,
                    screenW);
                const int64_t targetCenterY = ClampCenter(
                    static_cast<int64_t>(std::llround(h * (1.0 - kArcDpadBottomRatio))),
                    cur.height,
                    screenH);
                const int64_t dpadDx = (targetCenterX - cur.width / 2) - base.x;
                const int64_t dpadDy = (targetCenterY - cur.height / 2) - base.y;
                for (void* obj : dpadGroup) {
                    if (ApplyToControl(obj, dpadDx, dpadDy, gen)) {
                        ++updatedCount;
                    }
                }
            }
        }

        const int64_t atkCenterX =
            static_cast<int64_t>(std::llround(w - atkEdgeX));
        const int64_t atkCenterY =
            static_cast<int64_t>(std::llround(h * (1.0 - kArcAttackBottomRatio)));
        if (attackBtn != nullptr &&
            ApplyToControlCenter(attackBtn, atkCenterX, atkCenterY, screenW, screenH, gen)) {
            ++updatedCount;
        }

        const double arcRadius = h * kArcRadiusHeightRatio;
        const double upperRad = kArcSlotAnglesDeg.back() * kPi / 180.0;
        const int64_t upperSlotX =
            atkCenterX + static_cast<int64_t>(std::llround(arcRadius * std::cos(upperRad)));
        const int64_t upperSlotY =
            atkCenterY + static_cast<int64_t>(std::llround(arcRadius * std::sin(upperRad)));

        if (uiRoot != nullptr) {
            const int count = api_.getCount(uiRoot);
            for (int i = 0; i < count; ++i) {
                void* child = api_.getChild(uiRoot, i);
                if (child == nullptr) {
                    continue;
                }
                const int64_t id = api_.getId(child);
                if (id >= 8 && id <= 13) {
                    const size_t slotIdx = static_cast<size_t>(id - 8);
                    const double rad = kArcSlotAnglesDeg[slotIdx] * kPi / 180.0;
                    const int64_t cx =
                        atkCenterX + static_cast<int64_t>(std::llround(arcRadius * std::cos(rad)));
                    const int64_t cy =
                        atkCenterY + static_cast<int64_t>(std::llround(arcRadius * std::sin(rad)));
                    if (ApplyToControlCenter(child, cx, cy, screenW, screenH, gen)) {
                        ++updatedCount;
                    }
                } else if (id == 7) {
                    const int64_t swapX = upperSlotX +
                        static_cast<int64_t>(std::llround(h * kArcSwapOffsetXHeightRatio));
                    const int64_t swapY = upperSlotY +
                        static_cast<int64_t>(std::llround(h * kArcSwapOffsetYHeightRatio));
                    if (ApplyToControlCenter(child, swapX, swapY, screenW, screenH, gen)) {
                        ++updatedCount;
                    }
                }
            }
        }

        PruneStaleEntries(gen);
        return updatedCount;
    }

    const int64_t sideShift = static_cast<int64_t>(std::llround(screenW * clamped.sideRatio));
    const int64_t liftShift = static_cast<int64_t>(std::llround(screenH * clamped.liftRatio));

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
