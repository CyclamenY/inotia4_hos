#include "runtime/play_control_layout.h"

#include <gtest/gtest.h>

#include <limits>
#include <vector>

namespace inotia4::runtime {
namespace {

struct FakeControl {
    int64_t id = 0;
    ControlRect rect{};
};

struct FakeTree {
    std::vector<FakeControl*> uiChildren;
    std::vector<FakeControl*> vkChildren;
    int screenW = 1381;
    int screenH = 640;
    int uiRootMarker = 1;
    int vkRootMarker = 2;
};

FakeTree* g_activeTree = nullptr;

void* FakeGetUiRoot() {
    return g_activeTree != nullptr ? &g_activeTree->uiRootMarker : nullptr;
}

void* FakeGetVkRoot() {
    return g_activeTree != nullptr ? &g_activeTree->vkRootMarker : nullptr;
}

int FakeGetCount(void* parent) {
    if (g_activeTree == nullptr || parent == nullptr) {
        return 0;
    }
    if (parent == &g_activeTree->uiRootMarker) {
        return static_cast<int>(g_activeTree->uiChildren.size());
    }
    if (parent == &g_activeTree->vkRootMarker) {
        return static_cast<int>(g_activeTree->vkChildren.size());
    }
    return 0;
}

void* FakeGetChild(void* parent, int index) {
    if (g_activeTree == nullptr || parent == nullptr || index < 0) {
        return nullptr;
    }
    const auto& vec = (parent == &g_activeTree->uiRootMarker)
                          ? g_activeTree->uiChildren
                          : g_activeTree->vkChildren;
    if (index >= static_cast<int>(vec.size())) {
        return nullptr;
    }
    return vec[static_cast<size_t>(index)];
}

int64_t FakeGetId(void* obj) {
    return obj != nullptr ? static_cast<FakeControl*>(obj)->id : -1;
}

ControlRect FakeGetRelativeRect(void* obj) {
    return obj != nullptr ? static_cast<FakeControl*>(obj)->rect : ControlRect{};
}

ControlRect FakeSetRect(void* obj, int64_t x, int64_t y, int64_t w, int64_t h) {
    if (obj == nullptr) {
        return ControlRect{};
    }
    auto* ctrl = static_cast<FakeControl*>(obj);
    const ControlRect prev = ctrl->rect;
    ctrl->rect = ControlRect{x, y, w, h};
    return prev;
}

int FakeGetScreenWidth() {
    return g_activeTree != nullptr ? g_activeTree->screenW : 0;
}

int FakeGetScreenHeight() {
    return g_activeTree != nullptr ? g_activeTree->screenH : 0;
}

PlayControlApi MakeFakeApi() {
    PlayControlApi api;
    api.getUiRoot = &FakeGetUiRoot;
    api.getVirtualKeyRoot = &FakeGetVkRoot;
    api.getCount = &FakeGetCount;
    api.getChild = &FakeGetChild;
    api.getId = &FakeGetId;
    api.getRelativeRect = &FakeGetRelativeRect;
    api.setRect = &FakeSetRect;
    api.getScreenWidth = &FakeGetScreenWidth;
    api.getScreenHeight = &FakeGetScreenHeight;
    return api;
}

} // namespace

TEST(PlayControlLayoutTest, ShiftsOnlyGameplayGroupsInwardAndUpwardWithoutDrift) {
    FakeTree tree;
    FakeControl leftMenu{1, {1, 155, 75, 75}};
    FakeControl minimap{5, {0, 0, 140, 140}};
    FakeControl swapBtn{7, {1300, 320, 75, 75}};
    FakeControl slot0{8, {1290, 440, 80, 80}};
    FakeControl slot5{13, {1000, 540, 80, 80}};
    FakeControl actionBtn{20, {1200, 460, 159, 160}};
    FakeControl dpadMain{21, {10, 378, 252, 252}};
    FakeControl dpadZone{30, {177, 450, 70, 90}};
    FakeControl otherVk{99, {50, 50, 40, 40}};

    tree.uiChildren = {&leftMenu, &minimap, &swapBtn, &slot0, &slot5};
    tree.vkChildren = {&actionBtn, &dpadMain, &dpadZone, &otherVk};
    g_activeTree = &tree;

    PlayControlLayoutApplier applier;
    applier.SetApi(MakeFakeApi());

    // 10% width of 1381 = 138, 10% height of 640 = 64
    const size_t updated = applier.Apply(PlayControlOffsets{0.10f, 0.10f});
    EXPECT_EQ(updated, 6u);

    // Untouched controls stay put
    EXPECT_EQ(leftMenu.rect.x, 1);
    EXPECT_EQ(leftMenu.rect.y, 155);
    EXPECT_EQ(minimap.rect.x, 0);
    EXPECT_EQ(minimap.rect.y, 0);
    EXPECT_EQ(otherVk.rect.x, 50);
    EXPECT_EQ(otherVk.rect.y, 50);

    // Left D-pad moves right (+138) and up (-64)
    EXPECT_EQ(dpadMain.rect.x, 148);
    EXPECT_EQ(dpadMain.rect.y, 314);
    EXPECT_EQ(dpadZone.rect.x, 315);
    EXPECT_EQ(dpadZone.rect.y, 386);

    // Right action/swap/shortcut slots move left (-138) and up (-64)
    EXPECT_EQ(actionBtn.rect.x, 1062);
    EXPECT_EQ(actionBtn.rect.y, 396);
    EXPECT_EQ(swapBtn.rect.x, 1162);
    EXPECT_EQ(swapBtn.rect.y, 256);
    EXPECT_EQ(slot0.rect.x, 1152);
    EXPECT_EQ(slot0.rect.y, 376);
    EXPECT_EQ(slot5.rect.x, 862);
    EXPECT_EQ(slot5.rect.y, 476);

    // Repeated Apply is idempotent (no drift)
    applier.Apply(PlayControlOffsets{0.10f, 0.10f});
    EXPECT_EQ(dpadMain.rect.x, 148);
    EXPECT_EQ(dpadMain.rect.y, 314);
    EXPECT_EQ(actionBtn.rect.x, 1062);
    EXPECT_EQ(actionBtn.rect.y, 396);

    // Resetting offsets back to (0, 0) restores exact original coordinates
    applier.Apply(PlayControlOffsets{0.0f, 0.0f});
    EXPECT_EQ(dpadMain.rect.x, 10);
    EXPECT_EQ(dpadMain.rect.y, 378);
    EXPECT_EQ(actionBtn.rect.x, 1200);
    EXPECT_EQ(actionBtn.rect.y, 460);
    EXPECT_EQ(slot0.rect.x, 1290);
    EXPECT_EQ(slot0.rect.y, 440);

    g_activeTree = nullptr;
}

TEST(PlayControlLayoutTest, RebasesCleanlyAfterControlRecreationAndPointerReuse) {
    FakeTree tree;
    FakeControl dpadMain{21, {10, 378, 252, 252}};
    tree.vkChildren = {&dpadMain};
    g_activeTree = &tree;

    PlayControlLayoutApplier applier;
    applier.SetApi(MakeFakeApi());

    applier.Apply(PlayControlOffsets{0.10f, 0.05f});
    EXPECT_EQ(dpadMain.rect.x, 148);
    EXPECT_EQ(dpadMain.rect.y, 346);

    // Simulate UIPlay_Create resetting control at the same address back to base position
    dpadMain.rect = ControlRect{10, 378, 252, 252};
    applier.Apply(PlayControlOffsets{0.10f, 0.05f});
    EXPECT_EQ(dpadMain.rect.x, 148);
    EXPECT_EQ(dpadMain.rect.y, 346);

    g_activeTree = nullptr;
}

TEST(PlayControlLayoutTest, ClampsInvalidAndOversizedOffsets) {
    const PlayControlOffsets neg = ClampPlayControlOffsets(PlayControlOffsets{-0.5f, -1.0f});
    EXPECT_FLOAT_EQ(neg.sideRatio, 0.0f);
    EXPECT_FLOAT_EQ(neg.liftRatio, 0.0f);

    const PlayControlOffsets nanVals = ClampPlayControlOffsets(
        PlayControlOffsets{std::numeric_limits<float>::quiet_NaN(),
                           std::numeric_limits<float>::infinity()});
    EXPECT_FLOAT_EQ(nanVals.sideRatio, 0.0f);
    EXPECT_FLOAT_EQ(nanVals.liftRatio, 0.0f);

    const PlayControlOffsets huge = ClampPlayControlOffsets(PlayControlOffsets{0.9f, 0.9f});
    EXPECT_FLOAT_EQ(huge.sideRatio, kMaxPlayControlSideRatio);
    EXPECT_FLOAT_EQ(huge.liftRatio, kMaxPlayControlLiftRatio);
}

TEST(PlayControlLayoutTest, AppliesGenshinArcLayoutAndRestoresOriginal) {
    FakeTree tree;
    FakeControl leftMenu{1, {1, 155, 75, 75}};
    FakeControl swapBtn{7, {1300, 320, 75, 75}};
    FakeControl slot0{8, {1290, 440, 80, 80}};
    FakeControl slot1{9, {1200, 460, 80, 80}};
    FakeControl slot2{10, {1110, 480, 80, 80}};
    FakeControl slot3{11, {1020, 500, 80, 80}};
    FakeControl slot4{12, {930, 520, 80, 80}};
    FakeControl slot5{13, {840, 540, 80, 80}};
    FakeControl actionBtn{20, {1200, 460, 159, 160}};
    FakeControl dpadMain{21, {10, 378, 252, 252}};
    FakeControl dpadZone{30, {177, 450, 70, 90}};

    tree.uiChildren = {&leftMenu, &swapBtn, &slot0, &slot1, &slot2, &slot3, &slot4, &slot5};
    tree.vkChildren = {&actionBtn, &dpadMain, &dpadZone};
    g_activeTree = &tree;

    PlayControlLayoutApplier applier;
    applier.SetApi(MakeFakeApi());

    const size_t updated = applier.Apply(PlayControlOffsets{0.0f, 0.0f, PlayControlLayoutPreset::kGenshinArc});
    EXPECT_EQ(updated, 10u);

    // Left menu untouched
    EXPECT_EQ(leftMenu.rect.x, 1);
    EXPECT_EQ(leftMenu.rect.y, 155);

    // D-pad main center follows world-edge formula: E=210.5, dpadEdgeX=210.5+42.2=253, y=640-152.3=488
    const int64_t dpadCenterX = dpadMain.rect.x + dpadMain.rect.width / 2;
    const int64_t dpadCenterY = dpadMain.rect.y + dpadMain.rect.height / 2;
    EXPECT_EQ(dpadCenterX, 253);
    EXPECT_EQ(dpadCenterY, 488);

    // D-pad directional sub-zone shifts by the exact same delta as dpadMain
    EXPECT_EQ(dpadZone.rect.x - 177, dpadMain.rect.x - 10);
    EXPECT_EQ(dpadZone.rect.y - 450, dpadMain.rect.y - 378);

    // Attack button sits lifted & inward at (1381 - (210.5+76.2) = 1094, 640-217.6 = 422)
    const int64_t atkCx = actionBtn.rect.x + actionBtn.rect.width / 2;
    const int64_t atkCy = actionBtn.rect.y + actionBtn.rect.height / 2;
    EXPECT_EQ(atkCx, 1094);
    EXPECT_EQ(atkCy, 422);

    // All 6 shortcut slots stay inside screen bounds and curve upward from slot 0 to slot 5
    EXPECT_LT(slot5.rect.y, slot0.rect.y);
    EXPECT_GT(slot5.rect.x, slot0.rect.x);
    EXPECT_LT(swapBtn.rect.y, slot5.rect.y);

    // Verify 4:3 foldable inner screen (853x640) clamps to min bezel floor (130..147)
    tree.screenW = 853;
    tree.screenH = 640;
    applier.Apply(PlayControlOffsets{0.0f, 0.0f, PlayControlLayoutPreset::kGenshinArc});
    EXPECT_EQ(dpadMain.rect.x + dpadMain.rect.width / 2, 130);
    EXPECT_EQ(853 - (actionBtn.rect.x + actionBtn.rect.width / 2), 147);

    // Verify 24:9 ultra-wide (1707x640) clamps thumb reach at 0.48 * H = 307 from each edge
    tree.screenW = 1707;
    tree.screenH = 640;
    applier.Apply(PlayControlOffsets{0.0f, 0.0f, PlayControlLayoutPreset::kGenshinArc});
    EXPECT_EQ(dpadMain.rect.x + dpadMain.rect.width / 2, 307);
    EXPECT_EQ(1707 - (actionBtn.rect.x + actionBtn.rect.width / 2), 307);

    // Switching back to Offset (0, 0) restores exact original coordinates
    applier.Apply(PlayControlOffsets{0.0f, 0.0f, PlayControlLayoutPreset::kOffset});
    EXPECT_EQ(dpadMain.rect.x, 10);
    EXPECT_EQ(dpadMain.rect.y, 378);
    EXPECT_EQ(dpadZone.rect.x, 177);
    EXPECT_EQ(dpadZone.rect.y, 450);
    EXPECT_EQ(actionBtn.rect.x, 1200);
    EXPECT_EQ(actionBtn.rect.y, 460);
    EXPECT_EQ(swapBtn.rect.x, 1300);
    EXPECT_EQ(swapBtn.rect.y, 320);

    g_activeTree = nullptr;
}

} // namespace inotia4::runtime
