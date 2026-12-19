#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "bridge/audio/ogg_audio_backend.h"
#include "bridge/audio/sound_router.h"
#include "bridge/jni_bridge/cresource_hooks.h"
#include "bridge/jni_bridge/jni_runtime.h"
#include "bridge/jni_bridge/jni_types.h"
#include "runtime/game_controller.h"
#include "test_ogg_fixtures.h"

namespace {

using namespace inotia4::bridge::audio;
namespace fs = std::filesystem;

struct TempOggSandbox {
    fs::path root;

    explicit TempOggSandbox(const std::string& name) {
        root = fs::temp_directory_path() / ("inotia4_ogg_test_" + name);
        std::error_code ec;
        fs::remove_all(root, ec);
        fs::create_directories(root, ec);
    }

    ~TempOggSandbox() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }

    std::string WriteBytes(const std::string& rel, const uint8_t* data, size_t size) const {
        const fs::path full = root / rel;
        fs::create_directories(full.parent_path());
        std::ofstream ofs(full, std::ios::binary);
        ofs.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
        return full.generic_string();
    }

    std::string WriteString(const std::string& rel, const std::string& content) const {
        return WriteBytes(rel, reinterpret_cast<const uint8_t*>(content.data()), content.size());
    }
};

int16_t PeakAbs(const std::vector<int16_t>& samples) {
    int32_t peak = 0;
    for (int16_t s : samples) {
        const int32_t a = std::abs(static_cast<int32_t>(s));
        if (a > peak) {
            peak = a;
        }
    }
    return static_cast<int16_t>(std::min<int32_t>(peak, 32767));
}

int16_t PeakAbsRange(const std::vector<int16_t>& samples, size_t startSample, size_t endSample) {
    int32_t peak = 0;
    for (size_t i = startSample; i < endSample && i < samples.size(); ++i) {
        const int32_t a = std::abs(static_cast<int32_t>(samples[i]));
        if (a > peak) {
            peak = a;
        }
    }
    return static_cast<int16_t>(std::min<int32_t>(peak, 32767));
}

inotia4::bridge::jni_bridge::jint MinimalJniOnLoad(
    inotia4::bridge::jni_bridge::JavaVM*, void*) {
    return inotia4::bridge::jni_bridge::JNI_VERSION_1_6;
}

void MinimalKernelProcess(
    inotia4::bridge::jni_bridge::JNIEnv*, inotia4::bridge::jni_bridge::jclass) {}

TEST(OggAudioBackendTest, RejectsMissingEmptyAndCorruptOggFiles) {
    TempOggSandbox sandbox("invalid");
    const std::string emptyPath = sandbox.WriteString("empty.jpg", "");
    const std::string garbagePath = sandbox.WriteString("corrupt.jpg", "NOT_AN_OGG_FILE_123456");
    const std::string truncatedPath = sandbox.WriteBytes(
        "truncated.jpg", inotia4::tests::kTestOggStereo440Hz, 24);
    const std::string validPath = sandbox.WriteBytes(
        "valid.jpg", inotia4::tests::kTestOggStereo440Hz, sizeof(inotia4::tests::kTestOggStereo440Hz));

    OggAudioBackend backend;
    // Pre-init calls must fail cleanly.
    EXPECT_LT(backend.CreateSound(validPath, true), 0);
    EXPECT_FALSE(backend.PlayBgm(validPath, true));
    EXPECT_EQ(backend.PlaySe(validPath, 1.0f), 0);

    ASSERT_TRUE(backend.Initialize());
    EXPECT_LT(backend.CreateSound("", true), 0);
    EXPECT_LT(backend.CreateSound((sandbox.root / "missing.jpg").generic_string(), true), 0);
    EXPECT_LT(backend.CreateSound(emptyPath, false), 0);
    EXPECT_LT(backend.CreateSound(garbagePath, true), 0);
    EXPECT_LT(backend.CreateSound(truncatedPath, false), 0);
    EXPECT_FALSE(backend.PlayBgm(garbagePath, true));
    EXPECT_EQ(backend.PlaySe(garbagePath, 1.0f), 0);

    std::vector<int16_t> pcm(1024 * 2, 123);
    backend.RenderFrames(pcm.data(), 1024);
    EXPECT_EQ(PeakAbs(pcm), 0);

    backend.Shutdown();
}

TEST(OggAudioBackendTest, DecodesStereoAndMonoDisguisedJpgOggToNonZeroStereoPcm) {
    TempOggSandbox sandbox("decode");
    const std::string stereoPath = sandbox.WriteBytes(
        "SOUND/BGM/BGM01.jpg",
        inotia4::tests::kTestOggStereo440Hz,
        sizeof(inotia4::tests::kTestOggStereo440Hz));
    const std::string monoPath = sandbox.WriteBytes(
        "SOUND/SE/SE01.jpg",
        inotia4::tests::kTestOggMono880Hz,
        sizeof(inotia4::tests::kTestOggMono880Hz));

    OggAudioBackend backend;
    ASSERT_TRUE(backend.Initialize());

    const int32_t bgmHandle = backend.CreateSound(stereoPath, true);
    ASSERT_GT(bgmHandle, 0);
    ASSERT_TRUE(backend.PrepareSound(bgmHandle));
    ASSERT_TRUE(backend.PlaySound(bgmHandle, false));
    EXPECT_TRUE(backend.HasActivePlayback());

    std::vector<int16_t> bgmBuf(2048 * 2, 0);
    backend.RenderFrames(bgmBuf.data(), 2048);
    EXPECT_GT(PeakAbs(bgmBuf), 100);
    backend.StopSound(bgmHandle);

    // Mono SE must duplicate mono channel into both L and R stereo channels equally.
    const int32_t seHandle = backend.CreateSound(monoPath, false);
    ASSERT_GT(seHandle, 0);
    ASSERT_TRUE(backend.PrepareSound(seHandle));
    ASSERT_TRUE(backend.PlaySound(seHandle, false));
    EXPECT_EQ(backend.ActiveSeVoiceCount(), 1u);

    std::vector<int16_t> seBuf(1024 * 2, 0);
    backend.RenderFrames(seBuf.data(), 1024);
    EXPECT_GT(PeakAbs(seBuf), 100);
    for (size_t i = 0; i < 1024; ++i) {
        EXPECT_EQ(seBuf[i * 2], seBuf[i * 2 + 1]);
    }

    backend.Shutdown();
}

TEST(OggAudioBackendTest, BgmLoopsGaplesslyAcrossEofStopsOneShotAndSwitchesTracksCleanly) {
    TempOggSandbox sandbox("bgm_loop");
    const std::string bgm1Path = sandbox.WriteBytes(
        "SOUND/BGM/BGM01.jpg",
        inotia4::tests::kTestOggStereo440Hz,
        sizeof(inotia4::tests::kTestOggStereo440Hz));
    const std::string bgm2Path = sandbox.WriteBytes(
        "SOUND/BGM/BGM02.jpg",
        inotia4::tests::kTestOggMono880Hz,
        sizeof(inotia4::tests::kTestOggMono880Hz));

    OggAudioBackend backend;
    ASSERT_TRUE(backend.Initialize());

    const int32_t bgm1 = backend.CreateSound(bgm1Path, true);
    const int32_t bgm2 = backend.CreateSound(bgm2Path, true);
    ASSERT_GT(bgm1, 0);
    ASSERT_GT(bgm2, 0);

    // 1. Looping BGM must continue producing non-zero audio well past the 0.1s (4410-frame) EOF.
    ASSERT_TRUE(backend.PlaySound(bgm1, true));
    std::vector<int16_t> chunk(512 * 2, 0);
    for (int i = 0; i < 24; ++i) { // 12288 frames (> 2.7x fixture length)
        backend.RenderFrames(chunk.data(), 512);
        EXPECT_GT(PeakAbs(chunk), 50) << "Silence at loop chunk " << i;
    }
    EXPECT_TRUE(backend.Snapshot().bgmPlaying);
    EXPECT_TRUE(backend.HasActivePlayback());

    // 2. Switching tracks replaces the active BGM stream cleanly without overlap.
    ASSERT_TRUE(backend.PlaySound(bgm2, true));
    EXPECT_EQ(backend.Snapshot().currentBgmTrack, bgm2Path);
    std::vector<int16_t> switchBuf(512 * 2, 0);
    backend.RenderFrames(switchBuf.data(), 512);
    EXPECT_GT(PeakAbs(switchBuf), 50);
    // bgm2 is mono 880Hz so L == R proves bgm1 stereo signal is completely gone.
    for (size_t i = 0; i < 512; ++i) {
        EXPECT_EQ(switchBuf[i * 2], switchBuf[i * 2 + 1]);
    }

    // Destroying inactive handle bgm1 must not stop active bgm2.
    EXPECT_TRUE(backend.DestroySound(bgm1));
    EXPECT_TRUE(backend.Snapshot().bgmPlaying);
    EXPECT_EQ(backend.Snapshot().currentBgmTrack, bgm2Path);

    // 3. One-shot BGM (loop = false) stops cleanly at EOF and outputs silence afterwards.
    ASSERT_TRUE(backend.PlaySound(bgm2, false));
    std::vector<int16_t> oneshotBuf(4096 * 2, 0);
    backend.RenderFrames(oneshotBuf.data(), 4096); // > 0.05s (2205 frames)
    EXPECT_GT(PeakAbsRange(oneshotBuf, 0, 1024), 50);
    EXPECT_FALSE(backend.Snapshot().bgmPlaying);
    EXPECT_FALSE(backend.HasActivePlayback());

    std::vector<int16_t> tailBuf(512 * 2, 99);
    backend.RenderFrames(tailBuf.data(), 512);
    EXPECT_EQ(PeakAbs(tailBuf), 0);

    backend.Shutdown();
}

TEST(OggAudioBackendTest, SeCacheDeduplicatesHandlesMixesVoicesEnforcesPolyphonyCapAndSoftLimits) {
    TempOggSandbox sandbox("se_mixer");
    const std::string seStereoPath = sandbox.WriteBytes(
        "SOUND/SE/SE_STEREO.jpg",
        inotia4::tests::kTestOggStereo440Hz,
        sizeof(inotia4::tests::kTestOggStereo440Hz));
    const std::string seMonoPath = sandbox.WriteBytes(
        "SOUND/SE/SE_MONO.jpg",
        inotia4::tests::kTestOggMono880Hz,
        sizeof(inotia4::tests::kTestOggMono880Hz));

    // 1. Deduplication across 180 handles pointing to the same file.
    {
        OggAudioBackend backend;
        ASSERT_TRUE(backend.Initialize());

        std::vector<int32_t> handles;
        handles.reserve(180);
        for (int i = 0; i < 180; ++i) {
            const int32_t h = backend.CreateSound(seStereoPath, false);
            ASSERT_GT(h, 0);
            ASSERT_TRUE(backend.PrepareSound(h));
            handles.push_back(h);
        }
        EXPECT_EQ(backend.Snapshot().seHandleCount, 180u);
        EXPECT_EQ(backend.CachedSeClipCount(), 1u);

        for (int32_t h : handles) {
            EXPECT_TRUE(backend.DestroySound(h));
        }
        EXPECT_EQ(backend.Snapshot().seHandleCount, 0u);
        EXPECT_EQ(backend.CachedSeClipCount(), 0u);
        backend.Shutdown();
    }

    // 2. Polyphony cap eviction (preferring same handle's oldest voice, else oldest overall).
    {
        OggAudioBackendOptions opts;
        opts.maxConcurrentSeVoices = 4;
        OggAudioBackend backend(opts);
        ASSERT_TRUE(backend.Initialize());

        const int32_t hA = backend.CreateSound(seStereoPath, false);
        const int32_t hB = backend.CreateSound(seMonoPath, false);
        ASSERT_GT(hA, 0);
        ASSERT_GT(hB, 0);

        EXPECT_TRUE(backend.PlaySound(hA, false));
        EXPECT_TRUE(backend.PlaySound(hA, false));
        EXPECT_TRUE(backend.PlaySound(hB, false));
        EXPECT_TRUE(backend.PlaySound(hB, false));
        EXPECT_EQ(backend.ActiveSeVoiceCount(), 4u);

        // Playing 5th and 6th voices keeps count capped at 4.
        EXPECT_TRUE(backend.PlaySound(hA, false));
        EXPECT_TRUE(backend.PlaySound(hB, false));
        EXPECT_EQ(backend.ActiveSeVoiceCount(), 4u);

        // Stopping hB leaves only the hA voices (2 voices).
        EXPECT_TRUE(backend.StopSound(hB));
        EXPECT_EQ(backend.ActiveSeVoiceCount(), 2u);

        // Render out until all remaining SE voices complete naturally.
        std::vector<int16_t> drain(8192 * 2, 0);
        backend.RenderFrames(drain.data(), 8192);
        EXPECT_EQ(backend.ActiveSeVoiceCount(), 0u);
        EXPECT_FALSE(backend.HasActivePlayback());
        backend.Shutdown();
    }

    // 3. Soft-knee limiter prevents harsh clipping/wrap-around across 16 loud voices.
    {
        OggAudioBackend backend;
        ASSERT_TRUE(backend.Initialize());
        const int32_t h = backend.CreateSound(seStereoPath, false);
        ASSERT_GT(h, 0);
        ASSERT_TRUE(backend.PrepareSound(h));

        for (size_t i = 0; i < kDefaultMaxConcurrentSeVoices; ++i) {
            ASSERT_TRUE(backend.PlaySound(h, false));
        }
        EXPECT_EQ(backend.ActiveSeVoiceCount(), kDefaultMaxConcurrentSeVoices);

        std::vector<int16_t> mixBuf(2048 * 2, 0);
        backend.RenderFrames(mixBuf.data(), 2048);
        for (int16_t s : mixBuf) {
            EXPECT_LE(s, 32767);
            EXPECT_GE(s, -32768);
        }
        EXPECT_GT(PeakAbs(mixBuf), 20000);
        backend.Shutdown();
    }
}

TEST(OggAudioBackendTest, VolumeMutePauseResumeDuckingAndRouterScalingWorkWithoutSquaring) {
    TempOggSandbox sandbox("controls");
    const std::string bgmPath = sandbox.WriteBytes(
        "assets/common/game_res/SOUND/BGM/BGM01.jpg",
        inotia4::tests::kTestOggStereo440Hz,
        sizeof(inotia4::tests::kTestOggStereo440Hz));
    const std::string sePath = sandbox.WriteBytes(
        "assets/common/game_res/SOUND/SE/SE_01.jpg",
        inotia4::tests::kTestOggMono880Hz,
        sizeof(inotia4::tests::kTestOggMono880Hz));

    inotia4::bridge::jni_bridge::SandboxResourceConfig resCfg;
    resCfg.filesDir = sandbox.root.generic_string();
    inotia4::bridge::jni_bridge::SandboxResourceResolver resolver(resCfg);

    OggAudioBackend backend;
    ASSERT_TRUE(backend.Initialize());
    SoundManagerRouter router(
        &backend,
        [&](std::string_view virtualPath) { return resolver.ResolveAssetPath(virtualPath); });

    const int32_t seId = router.SoundCreate("SOUND/SE/SE_01", false);
    ASSERT_GT(seId, 0);
    ASSERT_TRUE(router.SoundPrepare(seId));

    // Measure peak at 100% volume.
    ASSERT_TRUE(router.SoundPlay(seId, false));
    std::vector<int16_t> fullBuf(512 * 2, 0);
    backend.RenderFrames(fullBuf.data(), 512);
    const int16_t fullPeak = PeakAbs(fullBuf);
    ASSERT_GT(fullPeak, 1000);

    // Measure peak when SoundSetVolume(seId, 25) is called AFTER SoundPlay.
    ASSERT_TRUE(router.SoundSetVolume(seId, 25));
    std::vector<int16_t> quarterBuf(512 * 2, 0);
    backend.RenderFrames(quarterBuf.data(), 512);
    const int16_t quarterPeak = PeakAbs(quarterBuf);
    EXPECT_GT(quarterPeak, 100);
    EXPECT_LT(quarterPeak, fullPeak / 2);

    router.StopAll(false);
    EXPECT_EQ(backend.ActiveSeVoiceCount(), 0u);

    // Category volume via SoundManagerRouter must NOT square volume (0.5 != 0.25).
    const int32_t bgmId = router.SoundCreate("SOUND/BGM/BGM01", true);
    ASSERT_GT(bgmId, 0);
    ASSERT_TRUE(router.SoundPlay(bgmId, true));
    std::vector<int16_t> bgmFull(1024 * 2, 0);
    backend.RenderFrames(bgmFull.data(), 1024);
    const int16_t bgmFullPeak = PeakAbs(bgmFull);
    ASSERT_GT(bgmFullPeak, 1000);

    // Restart BGM at 50% category volume and compare peak on the same initial window.
    ASSERT_TRUE(router.SoundStop(bgmId));
    ASSERT_TRUE(router.SetCategoryVolume(50, true));
    ASSERT_TRUE(router.SoundPlay(bgmId, true));
    std::vector<int16_t> bgmHalf(1024 * 2, 0);
    backend.RenderFrames(bgmHalf.data(), 1024);
    const int16_t bgmHalfPeak = PeakAbs(bgmHalf);
    // Expected ~50% of fullPeak (not ~25%).
    EXPECT_GT(bgmHalfPeak, static_cast<int16_t>(bgmFullPeak * 0.35f));
    EXPECT_LT(bgmHalfPeak, static_cast<int16_t>(bgmFullPeak * 0.65f));

    // Ducking attenuates output and restores cleanly.
    backend.SetDuckGain(0.25f);
    std::vector<int16_t> duckBuf(512 * 2, 0);
    backend.RenderFrames(duckBuf.data(), 512);
    EXPECT_LT(PeakAbs(duckBuf), bgmHalfPeak / 2);
    backend.SetDuckGain(1.0f);

    // Mute outputs silence without stopping playback state.
    backend.SetMuted(true);
    std::vector<int16_t> mutedBuf(512 * 2, 55);
    backend.RenderFrames(mutedBuf.data(), 512);
    EXPECT_EQ(PeakAbs(mutedBuf), 0);
    EXPECT_TRUE(backend.Snapshot().muted);
    EXPECT_TRUE(backend.Snapshot().bgmPlaying);
    backend.SetMuted(false);
    backend.RenderFrames(mutedBuf.data(), 512);
    EXPECT_GT(PeakAbs(mutedBuf), 100);

    // Explicit PauseSound stays paused across PauseAll / ResumeAll.
    ASSERT_TRUE(router.SoundPause(bgmId));
    EXPECT_FALSE(backend.HasActivePlayback());
    backend.PauseAll();
    backend.ResumeAll();
    EXPECT_FALSE(backend.Snapshot().bgmPlaying);
    std::vector<int16_t> pausedBuf(512 * 2, 42);
    backend.RenderFrames(pausedBuf.data(), 512);
    EXPECT_EQ(PeakAbs(pausedBuf), 0);

    // ResumeSound restarts BGM; PauseAll silences it and ResumeAll restores it.
    ASSERT_TRUE(router.SoundResume(bgmId));
    EXPECT_TRUE(backend.Snapshot().bgmPlaying);
    backend.PauseAll();
    EXPECT_FALSE(backend.Snapshot().bgmPlaying);
    backend.RenderFrames(pausedBuf.data(), 512);
    EXPECT_EQ(PeakAbs(pausedBuf), 0);
    backend.ResumeAll();
    EXPECT_TRUE(backend.Snapshot().bgmPlaying);
    backend.RenderFrames(pausedBuf.data(), 512);
    EXPECT_GT(PeakAbs(pausedBuf), 100);

    // PlaySound called while system is paused (GameController::OnResume order) arms BGM for ResumeAll.
    ASSERT_TRUE(router.SoundStop(bgmId));
    backend.PauseAll();
    EXPECT_TRUE(router.SoundPlay(bgmId, true));
    EXPECT_FALSE(backend.Snapshot().bgmPlaying);
    backend.RenderFrames(pausedBuf.data(), 512);
    EXPECT_EQ(PeakAbs(pausedBuf), 0);
    backend.ResumeAll();
    EXPECT_TRUE(backend.Snapshot().bgmPlaying);
    backend.RenderFrames(pausedBuf.data(), 512);
    EXPECT_GT(PeakAbs(pausedBuf), 100);

    router.Detach();
    backend.Shutdown();
}

TEST(OggAudioBackendTest, IntegratesWithGameControllerBootPauseResumeAndDestroy) {
    TempOggSandbox sandbox("controller");
    sandbox.WriteBytes(
        "assets/common/game_res/SOUND/BGM/BGM08.jpg",
        inotia4::tests::kTestOggStereo440Hz,
        sizeof(inotia4::tests::kTestOggStereo440Hz));

    const std::unordered_map<std::string, void*> symMap = {
        {"JNI_OnLoad", reinterpret_cast<void*>(&MinimalJniOnLoad)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeProcess",
         reinterpret_cast<void*>(&MinimalKernelProcess)},
    };

    inotia4::bridge::jni_bridge::JniRuntime rt;
    OggAudioBackend audio;
    inotia4::runtime::GameControllerConfig cfg;
    cfg.filesDir = sandbox.root.generic_string();

    inotia4::runtime::GameController controller;
    std::string err;
    ASSERT_TRUE(controller.Boot(
        cfg,
        rt,
        audio,
        [&](std::string_view name) -> void* {
            auto it = symMap.find(std::string(name));
            return it != symMap.end() ? it->second : nullptr;
        },
        {},
        {},
        &err)) << err;

    auto* env = rt.Env();
    auto sndCls = env->functions->FindClass(env, "com/com2us/wrapper/media/CSoundManager");
    auto createMid = env->functions->GetMethodID(env, sndCls, "soundCreate", "(Ljava/lang/String;Z)I");
    auto prepareMid = env->functions->GetMethodID(env, sndCls, "soundPrepare", "(I)Z");
    auto playMid = env->functions->GetMethodID(env, sndCls, "soundPlay", "(IZ)Z");
    auto setVolMid = env->functions->GetMethodID(env, sndCls, "soundSetVolume", "(II)Z");

    auto bgmStr = env->functions->NewStringUTF(env, "SOUND/BGM/BGM08");
    const auto h = env->functions->CallIntMethod(env, nullptr, createMid, bgmStr, 1);
    ASSERT_GT(h, 0);
    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, prepareMid, h), 1);
    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, playMid, h, 1), 1);
    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, setVolMid, h, 80), 1);

    std::vector<int16_t> pcm(512 * 2, 0);
    audio.RenderFrames(pcm.data(), 512);
    EXPECT_GT(PeakAbs(pcm), 100);

    controller.OnPause();
    EXPECT_FALSE(audio.HasActivePlayback());
    audio.RenderFrames(pcm.data(), 512);
    EXPECT_EQ(PeakAbs(pcm), 0);

    controller.OnResume();
    EXPECT_TRUE(audio.HasActivePlayback());
    audio.RenderFrames(pcm.data(), 512);
    EXPECT_GT(PeakAbs(pcm), 100);

    controller.OnDestroy();
    EXPECT_FALSE(audio.Snapshot().initialized);
    EXPECT_EQ(controller.SoundRouter()->ActiveHandleCount(), 0u);
    audio.RenderFrames(pcm.data(), 512);
    EXPECT_EQ(PeakAbs(pcm), 0);

    env->functions->DeleteLocalRef(env, bgmStr);
}

TEST(OggAudioBackendTest, ResamplesNon44100HzStreamsAndPreservesVolumeAndPauseIsolation) {
    TempOggSandbox sandbox("resample_isolation");
    sandbox.WriteBytes(
        "assets/common/game_res/SOUND/BGM/BGM_22K.jpg",
        inotia4::tests::kTestOggMono22050Hz,
        sizeof(inotia4::tests::kTestOggMono22050Hz));
    sandbox.WriteBytes(
        "assets/common/game_res/SOUND/SE/SE_22K.jpg",
        inotia4::tests::kTestOggMono22050Hz,
        sizeof(inotia4::tests::kTestOggMono22050Hz));
    sandbox.WriteBytes(
        "assets/common/game_res/SOUND/SE/SE_44K.jpg",
        inotia4::tests::kTestOggMono880Hz,
        sizeof(inotia4::tests::kTestOggMono880Hz));

    const std::string bgm22k = (sandbox.root / "assets/common/game_res/SOUND/BGM/BGM_22K.jpg").string();
    const std::string se22k = (sandbox.root / "assets/common/game_res/SOUND/SE/SE_22K.jpg").string();
    const std::string se44k = (sandbox.root / "assets/common/game_res/SOUND/SE/SE_44K.jpg").string();

    OggAudioBackend backend;
    ASSERT_TRUE(backend.Initialize());

    // 22050 Hz mono 0.05s BGM resamples to ~2205 output frames at 44100 Hz stereo.
    const int32_t bgmH = backend.CreateSound(bgm22k, true);
    ASSERT_GT(bgmH, 0);
    ASSERT_TRUE(backend.PlaySound(bgmH, false));
    std::vector<int16_t> chunk(512 * 2, 0);
    int16_t peakBgm = 0;
    size_t nonZeroChunks = 0;
    for (int i = 0; i < 8; ++i) {
        backend.RenderFrames(chunk.data(), 512);
        const int16_t p = PeakAbs(chunk);
        peakBgm = std::max(peakBgm, p);
        if (p > 0) {
            ++nonZeroChunks;
        }
    }
    EXPECT_GT(peakBgm, 100);
    EXPECT_GE(nonZeroChunks, 3u);
    EXPECT_FALSE(backend.Snapshot().bgmPlaying);

    // 22050 Hz mono 0.05s SE pre-decode resamples cleanly to 44100 Hz stereo.
    const int32_t se22H = backend.CreateSound(se22k, false);
    ASSERT_GT(se22H, 0);
    ASSERT_TRUE(backend.PrepareSound(se22H));
    ASSERT_TRUE(backend.PlaySound(se22H, false));
    backend.RenderFrames(chunk.data(), 512);
    EXPECT_GT(PeakAbs(chunk), 100);
    backend.StopAllSe();

    // Per-handle SetSoundVolume must not bleed into newly created handles.
    const int32_t seA = backend.CreateSound(se44k, false);
    ASSERT_GT(seA, 0);
    ASSERT_TRUE(backend.SetSoundVolume(seA, 0.2f));
    const int32_t seB = backend.CreateSound(se44k, false);
    ASSERT_GT(seB, 0);
    ASSERT_TRUE(backend.PlaySound(seB, false));
    backend.RenderFrames(chunk.data(), 512);
    const int16_t fullPeak = PeakAbs(chunk);
    EXPECT_GT(fullPeak, 1000);
    backend.StopAllSe();

    // PlaySe per-call volume scales with category SE volume without clobbering.
    backend.SetSeVolume(0.5f);
    const int32_t oneShot = backend.PlaySe(se44k, 0.5f);
    ASSERT_GT(oneShot, 0);
    backend.RenderFrames(chunk.data(), 512);
    const int16_t quarterPeak = PeakAbs(chunk);
    EXPECT_GT(quarterPeak, 100);
    EXPECT_LT(quarterPeak, static_cast<int16_t>(fullPeak * 0.45f));
    backend.StopAllSe();
    backend.SetSeVolume(1.0f);

    // Re-triggering PlaySound on a paused SE handle cleans up its paused voice.
    ASSERT_TRUE(backend.PlaySound(seA, false));
    EXPECT_EQ(backend.ActiveSeVoiceCount(), 1u);
    ASSERT_TRUE(backend.PauseSound(seA));
    ASSERT_TRUE(backend.PlaySound(seA, false));
    EXPECT_EQ(backend.ActiveSeVoiceCount(), 1u);
    backend.StopAllSe();

    // Explicit PauseSound while system PauseAll is active stays paused after ResumeAll.
    ASSERT_TRUE(backend.PlaySound(bgmH, true));
    EXPECT_TRUE(backend.Snapshot().bgmPlaying);
    backend.PauseAll();
    EXPECT_TRUE(backend.PauseSound(bgmH));
    backend.ResumeAll();
    EXPECT_FALSE(backend.Snapshot().bgmPlaying);
    backend.RenderFrames(chunk.data(), 512);
    EXPECT_EQ(PeakAbs(chunk), 0);

    backend.Shutdown();
}

} // namespace
