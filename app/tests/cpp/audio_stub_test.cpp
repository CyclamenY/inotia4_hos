#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "bridge/audio/audio_stub.h"
#include "bridge/audio/sound_router.h"
#include "bridge/jni_bridge/cresource_hooks.h"

namespace {

using namespace inotia4::bridge::audio;
namespace fs = std::filesystem;

struct TempAudioSandbox {
    fs::path root;

    explicit TempAudioSandbox(const std::string& name) {
        root = fs::temp_directory_path() / ("inotia4_audio_test_" + name);
        std::error_code ec;
        fs::remove_all(root, ec);
        fs::create_directories(root, ec);
    }

    ~TempAudioSandbox() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }

    void WriteAsset(const std::string& rel, const std::string& content) const {
        const fs::path full = root / rel;
        fs::create_directories(full.parent_path());
        std::ofstream ofs(full, std::ios::binary);
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    }
};

TEST(AudioStubTest, SilentLifecycleAndBgmAndSeStateTracking) {
    SilentAudioBackend backend;
    std::vector<std::string> logs;
    backend.SetLogCallback([&](std::string_view msg) { logs.emplace_back(msg); });

    // Pre-initialization calls fail gracefully without side effects.
    EXPECT_FALSE(backend.PlayBgm("SOUND/BGM/BGM01.jpg", true));
    EXPECT_EQ(backend.PlaySe("SOUND/SE/SE_01.jpg", 0.8f), 0);

    ASSERT_TRUE(backend.Initialize());
    EXPECT_TRUE(backend.Snapshot().initialized);

    EXPECT_TRUE(backend.PlayBgm("SOUND/BGM/BGM01.jpg", true));
    auto snap = backend.Snapshot();
    EXPECT_TRUE(snap.bgmPlaying);
    EXPECT_TRUE(snap.bgmLooping);
    EXPECT_EQ(snap.currentBgmTrack, "SOUND/BGM/BGM01.jpg");
    EXPECT_EQ(snap.bgmPlayCount, 1u);

    backend.SetBgmVolume(1.5f);
    EXPECT_FLOAT_EQ(backend.Snapshot().bgmVolume, 1.0f);
    backend.SetBgmVolume(-0.2f);
    EXPECT_FLOAT_EQ(backend.Snapshot().bgmVolume, 0.0f);

    backend.PauseBgm();
    EXPECT_FALSE(backend.Snapshot().bgmPlaying);
    backend.ResumeBgm();
    EXPECT_TRUE(backend.Snapshot().bgmPlaying);

    const int32_t h1 = backend.PlaySe("SOUND/SE/SE_001.jpg", 0.7f);
    const int32_t h2 = backend.PlaySe("SOUND/SE/SE_002.jpg", 0.5f);
    EXPECT_GT(h1, 0);
    EXPECT_GT(h2, h1);
    snap = backend.Snapshot();
    EXPECT_EQ(snap.sePlayCount, 2u);
    EXPECT_EQ(snap.lastSeTrack, "SOUND/SE/SE_002.jpg");
    EXPECT_EQ(snap.lastSeHandle, h2);

    backend.SetSeVolume(2.0f);
    EXPECT_FLOAT_EQ(backend.Snapshot().seVolume, 1.0f);

    backend.SetMuted(true);
    backend.PauseAll();
    snap = backend.Snapshot();
    EXPECT_TRUE(snap.muted);
    EXPECT_TRUE(snap.paused);
    EXPECT_FALSE(snap.bgmPlaying);

    backend.ResumeAll();
    EXPECT_FALSE(backend.Snapshot().paused);
    EXPECT_TRUE(backend.Snapshot().bgmPlaying);

    backend.StopBgm();
    EXPECT_FALSE(backend.Snapshot().bgmPlaying);
    EXPECT_TRUE(backend.Snapshot().currentBgmTrack.empty());

    backend.Shutdown();
    EXPECT_FALSE(backend.Snapshot().initialized);
    EXPECT_GE(logs.size(), 5u);
}

TEST(AudioStubTest, HandleLifecycleTracksBgmSeHandlesVolumeAndInvalidBoundaries) {
    SilentAudioBackend backend;

    // Pre-initialization handle creation must fail cleanly.
    EXPECT_LT(backend.CreateSound("/sandbox/SOUND/BGM/BGM01.jpg", true), 0);
    EXPECT_FALSE(backend.PrepareSound(1));
    EXPECT_FALSE(backend.PlaySound(1, true));
    EXPECT_FALSE(backend.PauseSound(1));
    EXPECT_FALSE(backend.ResumeSound(1));
    EXPECT_FALSE(backend.StopSound(1));
    EXPECT_FALSE(backend.SetSoundVolume(1, 0.5f));
    EXPECT_FALSE(backend.DestroySound(1));

    ASSERT_TRUE(backend.Initialize());
    EXPECT_LT(backend.CreateSound("", true), 0);

    const int32_t bgmHandle = backend.CreateSound("/sandbox/SOUND/BGM/BGM01.jpg", true);
    const int32_t seHandle = backend.CreateSound("/sandbox/SOUND/SE/A_Skill_01.jpg", false);
    ASSERT_GT(bgmHandle, 0);
    ASSERT_GT(seHandle, 0);
    EXPECT_NE(bgmHandle, seHandle);

    auto snap = backend.Snapshot();
    EXPECT_EQ(snap.activeSoundHandles, 2u);
    EXPECT_EQ(snap.bgmHandleCount, 1u);
    EXPECT_EQ(snap.seHandleCount, 1u);

    EXPECT_TRUE(backend.PrepareSound(bgmHandle));
    EXPECT_TRUE(backend.PrepareSound(seHandle));
    // Pause/Resume must fail on handles that are not playing/paused.
    EXPECT_FALSE(backend.PauseSound(bgmHandle));
    EXPECT_FALSE(backend.ResumeSound(bgmHandle));

    EXPECT_TRUE(backend.SetSoundVolume(bgmHandle, 0.6f));
    EXPECT_TRUE(backend.PlaySound(bgmHandle, true));

    // Destroying an inactive duplicate BGM handle must not clobber active BGM state.
    const int32_t dupBgmHandle = backend.CreateSound("/sandbox/SOUND/BGM/BGM01.jpg", true);
    ASSERT_GT(dupBgmHandle, 0);
    EXPECT_TRUE(backend.DestroySound(dupBgmHandle));
    EXPECT_TRUE(backend.Snapshot().bgmPlaying);
    EXPECT_EQ(backend.Snapshot().currentBgmTrack, "/sandbox/SOUND/BGM/BGM01.jpg");

    snap = backend.Snapshot();
    EXPECT_TRUE(snap.bgmPlaying);
    EXPECT_TRUE(snap.bgmLooping);
    EXPECT_EQ(snap.currentBgmTrack, "/sandbox/SOUND/BGM/BGM01.jpg");
    EXPECT_FLOAT_EQ(snap.bgmVolume, 0.6f);

    EXPECT_TRUE(backend.PauseSound(bgmHandle));
    EXPECT_FALSE(backend.Snapshot().bgmPlaying);
    // System PauseAll/ResumeAll must not resume a BGM explicitly paused via PauseSound.
    backend.PauseAll();
    backend.ResumeAll();
    EXPECT_FALSE(backend.Snapshot().bgmPlaying);

    EXPECT_TRUE(backend.ResumeSound(bgmHandle));
    EXPECT_TRUE(backend.Snapshot().bgmPlaying);
    // System PauseAll/ResumeAll restores BGM that was actively playing.
    backend.PauseAll();
    EXPECT_FALSE(backend.Snapshot().bgmPlaying);
    backend.ResumeAll();
    EXPECT_TRUE(backend.Snapshot().bgmPlaying);

    // Volume clamps out-of-range and NaN safely.
    EXPECT_TRUE(backend.SetSoundVolume(seHandle, 2.5f));
    EXPECT_TRUE(backend.PlaySound(seHandle, false));
    snap = backend.Snapshot();
    EXPECT_EQ(snap.lastSeHandle, seHandle);
    EXPECT_EQ(snap.lastSeTrack, "/sandbox/SOUND/SE/A_Skill_01.jpg");
    EXPECT_FLOAT_EQ(snap.seVolume, 1.0f);

    EXPECT_TRUE(backend.SetSoundVolume(seHandle, -0.5f));
    EXPECT_FLOAT_EQ(backend.Snapshot().seVolume, 0.0f);

    EXPECT_TRUE(backend.StopSound(bgmHandle));
    EXPECT_FALSE(backend.Snapshot().bgmPlaying);
    EXPECT_TRUE(backend.Snapshot().currentBgmTrack.empty());

    // Destroy removes handle and subsequent operations fail safely.
    EXPECT_TRUE(backend.DestroySound(bgmHandle));
    EXPECT_FALSE(backend.DestroySound(bgmHandle));
    EXPECT_FALSE(backend.PrepareSound(bgmHandle));
    EXPECT_FALSE(backend.PlaySound(bgmHandle, true));
    EXPECT_EQ(backend.Snapshot().activeSoundHandles, 1u);
    EXPECT_EQ(backend.Snapshot().bgmHandleCount, 0u);
    EXPECT_EQ(backend.Snapshot().seHandleCount, 1u);

    // Shutdown clears remaining handles.
    backend.Shutdown();
    EXPECT_EQ(backend.Snapshot().activeSoundHandles, 0u);
    EXPECT_FALSE(backend.PlaySound(seHandle, false));
}

TEST(SoundManagerRouterTest, ResolvesDisguisedJpgAudioPathsNormalizesVolumeAndTracksManyHandles) {
    TempAudioSandbox sandbox("router");
    sandbox.WriteAsset("assets/common/game_res/SOUND/BGM/BGM01.jpg", "OggS_BGM01");
    sandbox.WriteAsset("assets/common/game_res/SOUND/SE/A_Skill_01.jpg", "OggS_SE01");

    inotia4::bridge::jni_bridge::SandboxResourceConfig resCfg;
    resCfg.filesDir = sandbox.root.generic_string();
    inotia4::bridge::jni_bridge::SandboxResourceResolver resolver(resCfg);

    SilentAudioBackend backend;
    ASSERT_TRUE(backend.Initialize());

    std::vector<std::string> routerLogs;
    SoundManagerRouter router(
        &backend,
        [&](std::string_view virtualPath) { return resolver.ResolveAssetPath(virtualPath); },
        [&](std::string_view msg) { routerLogs.emplace_back(msg); });

    // Rejects missing paths, empty strings, and path traversal.
    EXPECT_EQ(router.SoundCreate("", true), -1);
    EXPECT_EQ(router.SoundCreate("../secret", false), -1);
    EXPECT_EQ(router.SoundCreate("SOUND/BGM/MISSING", true), -1);
    EXPECT_FALSE(routerLogs.empty());

    // Resolves virtual paths without .jpg extension to real sandbox .jpg files.
    const int32_t bgmId = router.SoundCreate("SOUND/BGM/BGM01", true);
    const int32_t seId = router.SoundCreate("SOUND/SE/A_Skill_01", false);
    ASSERT_GT(bgmId, 0);
    ASSERT_GT(seId, 0);
    EXPECT_NE(bgmId, seId);

    const auto bgmInfo = router.InspectHandle(bgmId);
    ASSERT_TRUE(bgmInfo.has_value());
    EXPECT_TRUE(bgmInfo->isBgm);
    EXPECT_NE(bgmInfo->resolvedPath.find("SOUND/BGM/BGM01.jpg"), std::string::npos);
    EXPECT_EQ(bgmInfo->state, SoundLifecycleState::kCreated);
    EXPECT_EQ(bgmInfo->volume, 100);

    EXPECT_TRUE(router.SoundPrepare(bgmId));
    EXPECT_TRUE(router.SoundPlay(bgmId, true));
    EXPECT_EQ(router.GetCurrentPlaying(true), bgmId);
    EXPECT_EQ(router.InspectHandle(bgmId)->state, SoundLifecycleState::kPlaying);
    EXPECT_TRUE(router.InspectHandle(bgmId)->loop);

    // Volume scale 0..100 clamps and normalizes to 0.0..1.0.
    EXPECT_FLOAT_EQ(SoundManagerRouter::NormalizeVolume(-10), 0.0f);
    EXPECT_FLOAT_EQ(SoundManagerRouter::NormalizeVolume(40), 0.4f);
    EXPECT_FLOAT_EQ(SoundManagerRouter::NormalizeVolume(255), 1.0f);

    EXPECT_TRUE(router.SoundSetVolume(bgmId, 40));
    EXPECT_EQ(router.SoundGetVolume(bgmId), 40);
    EXPECT_FLOAT_EQ(backend.Snapshot().bgmVolume, 0.4f);

    EXPECT_TRUE(router.SoundSetVolume(seId, 200));
    EXPECT_EQ(router.SoundGetVolume(seId), 100);
    EXPECT_TRUE(router.SoundSetVolume(seId, -5));
    EXPECT_EQ(router.SoundGetVolume(seId), 0);

    // Pause / Resume / Stop / Category controls.
    EXPECT_TRUE(router.SoundPause(bgmId));
    EXPECT_EQ(router.InspectHandle(bgmId)->state, SoundLifecycleState::kPaused);
    EXPECT_TRUE(router.SoundResume(bgmId));
    EXPECT_EQ(router.InspectHandle(bgmId)->state, SoundLifecycleState::kPlaying);
    EXPECT_TRUE(router.SoundStop(bgmId));
    EXPECT_EQ(router.GetCurrentPlaying(true), -1);

    EXPECT_TRUE(router.SoundPlay(seId, false));
    EXPECT_EQ(router.GetCurrentPlaying(false), seId);
    EXPECT_TRUE(router.SetCategoryVolume(60, false));
    EXPECT_EQ(router.GetCategoryVolume(false), 60);
    EXPECT_EQ(router.SoundGetVolume(seId), 60);
    router.StopAll(false);
    EXPECT_EQ(router.GetCurrentPlaying(false), -1);

    // Supports >170 simultaneous preloaded SE handles without an artificial cap.
    std::vector<int32_t> bulkHandles;
    for (int i = 0; i < 180; ++i) {
        const int32_t h = router.SoundCreate("SOUND/SE/A_Skill_01", false);
        ASSERT_GT(h, 0);
        ASSERT_TRUE(router.SoundPrepare(h));
        bulkHandles.push_back(h);
    }
    EXPECT_EQ(router.ActiveHandleCount(), 182u);
    for (int32_t h : bulkHandles) {
        EXPECT_TRUE(router.SoundDestroy(h));
    }

    EXPECT_TRUE(router.SoundDestroy(bgmId));
    EXPECT_FALSE(router.SoundDestroy(bgmId));
    EXPECT_EQ(router.SoundGetVolume(bgmId), -1);

    router.Detach();
    EXPECT_EQ(router.ActiveHandleCount(), 0u);
    EXPECT_EQ(router.SoundCreate("SOUND/BGM/BGM01", true), -1);
    EXPECT_FALSE(router.SoundPlay(seId, false));
}

} // namespace
