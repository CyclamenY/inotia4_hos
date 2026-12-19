#include "bridge/audio/ogg_audio_backend.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <sstream>
#include <utility>

#define STB_VORBIS_HEADER_ONLY
#include "third_party/stb_vorbis.c"

namespace inotia4::bridge::audio {

namespace {

template <typename SampleT>
void ExtractStereoSample(
    const SampleT* raw,
    int channels,
    size_t frameIdx,
    SampleT& outL,
    SampleT& outR) {
    if (channels == 1) {
        const SampleT s = raw[frameIdx];
        outL = s;
        outR = s;
    } else {
        const size_t base = frameIdx * static_cast<size_t>(channels);
        outL = raw[base];
        outR = raw[base + 1];
    }
}

stb_vorbis* OpenValidatedVorbis(
    const std::vector<uint8_t>& bytes,
    int& outChannels,
    int& outRate) {
    if (bytes.empty() || bytes.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return nullptr;
    }
    int err = VORBIS__no_error;
    stb_vorbis* v = stb_vorbis_open_memory(
        bytes.data(), static_cast<int>(bytes.size()), &err, nullptr);
    if (v == nullptr) {
        return nullptr;
    }
    const stb_vorbis_info info = stb_vorbis_get_info(v);
    if (info.channels <= 0 || info.sample_rate == 0) {
        stb_vorbis_close(v);
        return nullptr;
    }
    outChannels = info.channels;
    outRate = static_cast<int>(info.sample_rate);
    return v;
}

} // namespace

struct PcmClip {
    std::vector<int16_t> samples; // Interleaved 44100 Hz stereo.
    size_t frameCount = 0;
};

struct BgmDecoderState {
    std::shared_ptr<const std::vector<uint8_t>> encodedBytes;
    stb_vorbis* stream = nullptr;
    int srcChannels = 0;
    int srcRate = 0;
    bool resamplerPrimed = false;
    bool hitStreamEnd = false;
    float prevL = 0.0f;
    float prevR = 0.0f;
    float currL = 0.0f;
    float currR = 0.0f;
    double srcPhase = 0.0;

    ~BgmDecoderState() { Close(); }

    bool IsOpen() const { return stream != nullptr; }

    void Close() {
        if (stream != nullptr) {
            stb_vorbis_close(stream);
            stream = nullptr;
        }
        encodedBytes.reset();
        srcChannels = 0;
        srcRate = 0;
        ResetResampler();
    }

    void ResetResampler() {
        resamplerPrimed = false;
        hitStreamEnd = false;
        prevL = 0.0f;
        prevR = 0.0f;
        currL = 0.0f;
        currR = 0.0f;
        srcPhase = 0.0;
    }

    bool Open(std::shared_ptr<const std::vector<uint8_t>> bytes) {
        Close();
        if (!bytes) {
            return false;
        }
        int channels = 0;
        int rate = 0;
        stb_vorbis* v = OpenValidatedVorbis(*bytes, channels, rate);
        if (v == nullptr) {
            return false;
        }
        encodedBytes = std::move(bytes);
        stream = v;
        srcChannels = channels;
        srcRate = rate;
        ResetResampler();
        return true;
    }

    size_t ReadStereoFloatChunk(float* outStereo, size_t maxFrames) {
        if (stream == nullptr || maxFrames == 0 || srcChannels <= 0) {
            return 0;
        }
        constexpr size_t kMaxStackChannels = 16;
        constexpr size_t kChunkFrames = 256;
        const size_t wanted = std::min(maxFrames, kChunkFrames);
        const size_t ch = static_cast<size_t>(srcChannels);

        std::array<float, kChunkFrames * kMaxStackChannels> stackBuf{};
        std::vector<float> heapBuf;
        float* rawBuf = stackBuf.data();
        if (ch > kMaxStackChannels) {
            heapBuf.resize(wanted * ch);
            rawBuf = heapBuf.data();
        }

        const int got = stb_vorbis_get_samples_float_interleaved(
            stream, srcChannels, rawBuf, static_cast<int>(wanted * ch));
        if (got <= 0) {
            return 0;
        }
        const size_t gotFrames = static_cast<size_t>(got);
        for (size_t i = 0; i < gotFrames; ++i) {
            ExtractStereoSample(
                rawBuf, srcChannels, i, outStereo[i * 2], outStereo[i * 2 + 1]);
        }
        return gotFrames;
    }

    bool FetchNextResampledSourceFrame(float& outL, float& outR, bool loop, bool& outEof) {
        float stereo[2] = {0.0f, 0.0f};
        if (ReadStereoFloatChunk(stereo, 1) == 1) {
            outL = stereo[0];
            outR = stereo[1];
            return true;
        }
        if (!loop) {
            outEof = true;
            return false;
        }
        if (stb_vorbis_seek_start(stream) == 0) {
            outEof = true;
            return false;
        }
        if (ReadStereoFloatChunk(stereo, 1) == 1) {
            outL = stereo[0];
            outR = stereo[1];
            return true;
        }
        outEof = true;
        return false;
    }

    void MixInto(float* accumStereo, size_t frameCount, float gain, bool loop, bool& outReachedEof) {
        outReachedEof = false;
        if (stream == nullptr || frameCount == 0) {
            outReachedEof = (stream == nullptr);
            return;
        }

        if (srcRate == kMixerSampleRate) {
            constexpr size_t kBlockFrames = 256;
            std::array<float, kBlockFrames * 2> tmp{};
            size_t produced = 0;
            bool retriedAfterSeek = false;

            while (produced < frameCount) {
                const size_t want = std::min(frameCount - produced, kBlockFrames);
                const size_t got = ReadStereoFloatChunk(tmp.data(), want);
                if (got > 0) {
                    retriedAfterSeek = false;
                    if (gain != 0.0f) {
                        for (size_t i = 0; i < got; ++i) {
                            accumStereo[(produced + i) * 2] += tmp[i * 2] * gain;
                            accumStereo[(produced + i) * 2 + 1] += tmp[i * 2 + 1] * gain;
                        }
                    }
                    produced += got;
                }
                if (got < want) {
                    if (!loop) {
                        outReachedEof = true;
                        break;
                    }
                    if (got == 0 && retriedAfterSeek) {
                        outReachedEof = true;
                        break;
                    }
                    if (stb_vorbis_seek_start(stream) == 0) {
                        outReachedEof = true;
                        break;
                    }
                    retriedAfterSeek = (got == 0);
                }
            }
            return;
        }

        const double step = static_cast<double>(srcRate) / static_cast<double>(kMixerSampleRate);
        if (!resamplerPrimed) {
            bool eof = false;
            if (!FetchNextResampledSourceFrame(prevL, prevR, loop, eof)) {
                outReachedEof = true;
                return;
            }
            if (!FetchNextResampledSourceFrame(currL, currR, loop, eof)) {
                currL = prevL;
                currR = prevR;
                hitStreamEnd = !loop;
            }
            srcPhase = 0.0;
            resamplerPrimed = true;
        }

        for (size_t i = 0; i < frameCount; ++i) {
            if (hitStreamEnd) {
                outReachedEof = true;
                break;
            }
            if (gain != 0.0f) {
                const float t = static_cast<float>(srcPhase);
                const float sampleL = prevL + (currL - prevL) * t;
                const float sampleR = prevR + (currR - prevR) * t;
                accumStereo[i * 2] += sampleL * gain;
                accumStereo[i * 2 + 1] += sampleR * gain;
            }
            srcPhase += step;
            while (srcPhase >= 1.0) {
                srcPhase -= 1.0;
                prevL = currL;
                prevR = currR;
                bool eof = false;
                if (!FetchNextResampledSourceFrame(currL, currR, loop, eof)) {
                    hitStreamEnd = true;
                    break;
                }
            }
        }
    }
};

namespace {

constexpr size_t kMixBlockFrames = 512;

float ClampUnit(float value) {
    if (!(value >= 0.0f)) {
        return 0.0f;
    }
    return std::min(value, 1.0f);
}

float SoftLimitSample(float x) {
    if (!std::isfinite(x)) {
        return 0.0f;
    }
    constexpr float kKneeThreshold = 0.85f;
    constexpr float kHeadroom = 1.0f - kKneeThreshold;
    const float absX = std::abs(x);
    if (absX <= kKneeThreshold) {
        return x;
    }
    const float excess = absX - kKneeThreshold;
    const float limited = kKneeThreshold + kHeadroom * (excess / (excess + kHeadroom));
    return x >= 0.0f ? limited : -limited;
}

int16_t FloatToInt16(float x) {
    const float limited = SoftLimitSample(x);
    const float scaled = std::clamp(limited * 32767.0f, -32768.0f, 32767.0f);
    return static_cast<int16_t>(std::lrintf(scaled));
}

std::shared_ptr<const std::vector<uint8_t>> ReadFileBytes(std::string_view path) {
    if (path.empty()) {
        return nullptr;
    }
    std::ifstream ifs(std::string(path), std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) {
        return nullptr;
    }
    const std::ifstream::pos_type endPos = ifs.tellg();
    if (endPos <= 0) {
        return nullptr;
    }
    const auto byteCount = static_cast<uint64_t>(endPos);
    if (byteCount > static_cast<uint64_t>(std::numeric_limits<int>::max())) {
        return nullptr;
    }
    auto bytes = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(byteCount));
    ifs.seekg(0, std::ios::beg);
    if (!ifs.read(reinterpret_cast<char*>(bytes->data()), static_cast<std::streamsize>(byteCount))) {
        return nullptr;
    }
    return bytes;
}

bool ValidateOggBytes(const std::vector<uint8_t>& bytes) {
    int channels = 0;
    int rate = 0;
    stb_vorbis* v = OpenValidatedVorbis(bytes, channels, rate);
    if (v == nullptr) {
        return false;
    }
    stb_vorbis_close(v);
    return true;
}

std::shared_ptr<const PcmClip> DecodeOggClipFromMemory(const std::vector<uint8_t>& bytes) {
    if (bytes.empty() || bytes.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return nullptr;
    }
    int srcChannels = 0;
    int srcRate = 0;
    short* rawDecoded = nullptr;
    const int decodedFrames = stb_vorbis_decode_memory(
        bytes.data(), static_cast<int>(bytes.size()), &srcChannels, &srcRate, &rawDecoded);
    std::unique_ptr<short, decltype(&std::free)> decodedGuard(rawDecoded, &std::free);
    if (decodedFrames <= 0 || rawDecoded == nullptr || srcChannels <= 0 || srcRate <= 0) {
        return nullptr;
    }

    const size_t inFrames = static_cast<size_t>(decodedFrames);
    auto clip = std::make_shared<PcmClip>();
    if (srcRate == kMixerSampleRate) {
        clip->frameCount = inFrames;
        clip->samples.resize(inFrames * 2);
        for (size_t i = 0; i < inFrames; ++i) {
            ExtractStereoSample(
                rawDecoded, srcChannels, i, clip->samples[i * 2], clip->samples[i * 2 + 1]);
        }
        return clip;
    }

    const size_t outFrames = std::max<size_t>(
        1,
        static_cast<size_t>(std::ceil(
            static_cast<double>(inFrames) * static_cast<double>(kMixerSampleRate) /
            static_cast<double>(srcRate))));
    const double step = static_cast<double>(srcRate) / static_cast<double>(kMixerSampleRate);
    clip->frameCount = outFrames;
    clip->samples.resize(outFrames * 2);

    for (size_t i = 0; i < outFrames; ++i) {
        const double pos = static_cast<double>(i) * step;
        const size_t idx0 = std::min(static_cast<size_t>(pos), inFrames - 1);
        const size_t idx1 = std::min(idx0 + 1, inFrames - 1);
        const float frac = static_cast<float>(pos - static_cast<double>(idx0));

        int16_t l0 = 0;
        int16_t r0 = 0;
        int16_t l1 = 0;
        int16_t r1 = 0;
        ExtractStereoSample(rawDecoded, srcChannels, idx0, l0, r0);
        ExtractStereoSample(rawDecoded, srcChannels, idx1, l1, r1);

        const float interpL = static_cast<float>(l0) + static_cast<float>(l1 - l0) * frac;
        const float interpR = static_cast<float>(r0) + static_cast<float>(r1 - r0) * frac;
        clip->samples[i * 2] = static_cast<int16_t>(
            std::clamp(std::lrintf(interpL), -32768L, 32767L));
        clip->samples[i * 2 + 1] = static_cast<int16_t>(
            std::clamp(std::lrintf(interpR), -32768L, 32767L));
    }
    return clip;
}

} // namespace

OggAudioBackend::OggAudioBackend() = default;

OggAudioBackend::OggAudioBackend(OggAudioBackendOptions options) : options_(options) {}

OggAudioBackend::~OggAudioBackend() {
    Shutdown();
}

void OggAudioBackend::SetLogCallback(AudioLogCallback callback) {
    std::lock_guard<std::mutex> lock(mutex_);
    logCallback_ = std::move(callback);
}

void OggAudioBackend::EmitLog(std::string_view message) const {
    AudioLogCallback cb;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cb = logCallback_;
    }
    if (cb) {
        cb(message);
    }
}

OggAudioBackend::SoundEntry* OggAudioBackend::FindSoundLocked(int32_t handle) {
    if (!state_.initialized || handle <= 0) {
        return nullptr;
    }
    auto it = sounds_.find(handle);
    return it != sounds_.end() ? &it->second : nullptr;
}

void OggAudioBackend::PruneSeCacheLocked() {
    for (auto it = seCache_.begin(); it != seCache_.end();) {
        if (it->second.expired()) {
            it = seCache_.erase(it);
        } else {
            ++it;
        }
    }
}

void OggAudioBackend::RefreshHandleCountsLocked() {
    state_.activeSoundHandles = sounds_.size();
    size_t bgmCount = 0;
    size_t seCount = 0;
    for (const auto& kv : sounds_) {
        if (kv.second.isBgm) {
            ++bgmCount;
        } else {
            ++seCount;
        }
    }
    state_.bgmHandleCount = bgmCount;
    state_.seHandleCount = seCount;
}

bool OggAudioBackend::SeVoice::MixInto(
    float* accumStereo,
    size_t chunkFrames,
    float masterGain) {
    if (paused || !clip || clip->frameCount == 0) {
        return false;
    }
    const float voiceGain = volume * masterGain;
    const size_t clipFrames = clip->frameCount;
    const int16_t* src = clip->samples.data();
    size_t produced = 0;

    while (produced < chunkFrames) {
        if (frameCursor >= clipFrames) {
            if (loop) {
                frameCursor = 0;
            } else {
                break;
            }
        }
        const size_t avail = clipFrames - frameCursor;
        const size_t take = std::min(chunkFrames - produced, avail);
        if (voiceGain != 0.0f) {
            const float scale = voiceGain / 32768.0f;
            for (size_t i = 0; i < take; ++i) {
                const size_t sIdx = (frameCursor + i) * 2;
                const size_t dIdx = (produced + i) * 2;
                accumStereo[dIdx] += static_cast<float>(src[sIdx]) * scale;
                accumStereo[dIdx + 1] += static_cast<float>(src[sIdx + 1]) * scale;
            }
        }
        frameCursor += take;
        produced += take;
    }

    return frameCursor >= clipFrames && !loop;
}

void OggAudioBackend::RemoveSeVoicesLocked(int32_t handle, bool pausedOnly) {
    seVoices_.erase(
        std::remove_if(
            seVoices_.begin(),
            seVoices_.end(),
            [handle, pausedOnly](const SeVoice& v) {
                return v.handle == handle && (!pausedOnly || v.paused);
            }),
        seVoices_.end());
}

bool OggAudioBackend::HasUnpausedVoiceLocked(int32_t handle) const {
    return std::any_of(
        seVoices_.begin(),
        seVoices_.end(),
        [handle](const SeVoice& v) { return v.handle == handle && !v.paused; });
}

void OggAudioBackend::StopActiveBgmLocked(
    bool clearPlayingFlagOnEntries,
    std::unique_ptr<BgmDecoderState>* outOldStream) {
    if (outOldStream != nullptr) {
        *outOldStream = std::move(bgmStream_);
    } else if (bgmStream_) {
        bgmStream_->Close();
    }
    if (clearPlayingFlagOnEntries) {
        for (auto& kv : sounds_) {
            if (kv.second.isBgm) {
                kv.second.playing = false;
                kv.second.paused = false;
            }
        }
    } else if (activeBgmHandle_ > 0) {
        auto it = sounds_.find(activeBgmHandle_);
        if (it != sounds_.end()) {
            it->second.playing = false;
            it->second.paused = false;
        }
    }
    activeBgmHandle_ = 0;
    bgmPausedBySystem_ = false;
    state_.bgmPlaying = false;
    state_.currentBgmTrack.clear();
}

bool OggAudioBackend::EnsureSoundPrepared(
    int32_t handle,
    std::shared_ptr<const std::vector<uint8_t>>* outBgmBytes) {
    bool isBgm = false;
    std::string resolvedPath;
    std::shared_ptr<const std::vector<uint8_t>> encodedBytes;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        SoundEntry* entry = FindSoundLocked(handle);
        if (entry == nullptr) {
            return false;
        }
        isBgm = entry->isBgm;
        if (isBgm) {
            if (entry->prepared) {
                if (!entry->encodedBytes || entry->encodedBytes->empty()) {
                    return false;
                }
                if (outBgmBytes != nullptr) {
                    *outBgmBytes = entry->encodedBytes;
                }
                return true;
            }
            resolvedPath = entry->resolvedPath;
            encodedBytes = entry->encodedBytes;
        } else {
            if (entry->clip != nullptr) {
                entry->encodedBytes.reset();
                entry->prepared = true;
                return true;
            }
            auto cacheIt = seCache_.find(entry->resolvedPath);
            if (cacheIt != seCache_.end()) {
                if (auto cached = cacheIt->second.lock()) {
                    entry->clip = std::move(cached);
                    entry->encodedBytes.reset();
                    entry->prepared = true;
                    return true;
                }
            }
            resolvedPath = entry->resolvedPath;
            encodedBytes = entry->encodedBytes;
        }
    }

    // Perform file I/O and Ogg decoding outside `mutex_` so RenderFrames never stalls.
    if (!encodedBytes) {
        encodedBytes = ReadFileBytes(resolvedPath);
    }
    if (!encodedBytes || encodedBytes->empty()) {
        return false;
    }

    if (isBgm) {
        if (!ValidateOggBytes(*encodedBytes)) {
            return false;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        SoundEntry* entry = FindSoundLocked(handle);
        if (entry == nullptr || !entry->isBgm) {
            return false;
        }
        if (!entry->encodedBytes) {
            entry->encodedBytes = encodedBytes;
        }
        entry->prepared = true;
        if (outBgmBytes != nullptr) {
            *outBgmBytes = entry->encodedBytes;
        }
        return true;
    }

    std::shared_ptr<const PcmClip> clip = DecodeOggClipFromMemory(*encodedBytes);
    if (!clip || clip->frameCount == 0) {
        return false;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    SoundEntry* entry = FindSoundLocked(handle);
    if (entry == nullptr || entry->isBgm) {
        return false;
    }
    PruneSeCacheLocked();
    if (auto existing = seCache_[entry->resolvedPath].lock()) {
        clip = std::move(existing);
    } else {
        seCache_[entry->resolvedPath] = clip;
    }
    entry->clip = std::move(clip);
    entry->encodedBytes.reset();
    entry->prepared = true;
    return true;
}

void OggAudioBackend::EnqueueSeVoiceLocked(
    int32_t handle,
    std::shared_ptr<const PcmClip> clip,
    float baseVolume,
    float effectiveVolume,
    bool isHandleBound,
    bool loop) {
    if (!clip || clip->frameCount == 0 || options_.maxConcurrentSeVoices == 0) {
        return;
    }
    while (seVoices_.size() >= options_.maxConcurrentSeVoices) {
        auto victim = std::find_if(
            seVoices_.begin(),
            seVoices_.end(),
            [handle](const SeVoice& v) { return handle > 0 && v.handle == handle; });
        if (victim == seVoices_.end()) {
            victim = seVoices_.begin();
        }
        seVoices_.erase(victim);
    }
    SeVoice voice;
    voice.handle = handle;
    voice.clip = std::move(clip);
    voice.frameCursor = 0;
    voice.baseVolume = ClampUnit(baseVolume);
    voice.volume = ClampUnit(effectiveVolume);
    voice.isHandleBound = isHandleBound;
    voice.loop = loop;
    voice.paused = false;
    seVoices_.push_back(std::move(voice));
}

bool OggAudioBackend::Initialize() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!bgmStream_) {
            bgmStream_ = std::make_unique<BgmDecoderState>();
        }
        state_.initialized = true;
    }
    EmitLog("OggAudioBackend initialized (44100 Hz stereo software mixer)");
    return true;
}

void OggAudioBackend::Shutdown() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (bgmStream_) {
            bgmStream_->Close();
        }
        seVoices_.clear();
        sounds_.clear();
        seCache_.clear();
        state_.initialized = false;
        state_.paused = false;
        state_.bgmPlaying = false;
        state_.currentBgmTrack.clear();
        activeBgmHandle_ = 0;
        activeBgmVolume_ = categoryBgmVolume_;
        bgmPausedBySystem_ = false;
        RefreshHandleCountsLocked();
    }
    EmitLog("OggAudioBackend shutdown");
}

int32_t OggAudioBackend::CreateSound(std::string_view resolvedPath, bool isBgm) {
    if (resolvedPath.empty()) {
        return -1;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!state_.initialized) {
            return -1;
        }
        if (!isBgm) {
            auto cacheIt = seCache_.find(std::string(resolvedPath));
            if (cacheIt != seCache_.end()) {
                if (auto cached = cacheIt->second.lock()) {
                    const int32_t handle = AllocateUniquePositiveHandle(nextSoundHandle_, sounds_);
                    SoundEntry entry;
                    entry.handle = handle;
                    entry.resolvedPath = std::string(resolvedPath);
                    entry.isBgm = false;
                    entry.volume = categorySeVolume_;
                    entry.clip = std::move(cached);
                    sounds_.emplace(handle, std::move(entry));
                    RefreshHandleCountsLocked();
                    return handle;
                }
            }
        }
    }

    std::shared_ptr<const std::vector<uint8_t>> bytes = ReadFileBytes(resolvedPath);
    if (!bytes || !ValidateOggBytes(*bytes)) {
        std::ostringstream oss;
        oss << "CreateSound(ogg) rejected invalid/unreadable file: " << resolvedPath;
        EmitLog(oss.str());
        return -1;
    }

    int32_t handle = -1;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!state_.initialized) {
            return -1;
        }
        handle = AllocateUniquePositiveHandle(nextSoundHandle_, sounds_);
        SoundEntry entry;
        entry.handle = handle;
        entry.resolvedPath = std::string(resolvedPath);
        entry.isBgm = isBgm;
        entry.volume = isBgm ? categoryBgmVolume_ : categorySeVolume_;
        entry.encodedBytes = std::move(bytes);
        sounds_.emplace(handle, std::move(entry));
        RefreshHandleCountsLocked();
    }
    return handle;
}

bool OggAudioBackend::PrepareSound(int32_t handle) {
    return EnsureSoundPrepared(handle);
}

bool OggAudioBackend::PlaySound(int32_t handle, bool loop) {
    std::shared_ptr<const std::vector<uint8_t>> bgmBytes;
    if (!EnsureSoundPrepared(handle, &bgmBytes)) {
        return false;
    }

    std::unique_ptr<BgmDecoderState> nextStream;
    if (bgmBytes) {
        nextStream = std::make_unique<BgmDecoderState>();
        if (!nextStream->Open(std::move(bgmBytes))) {
            return false;
        }
    }

    std::unique_ptr<BgmDecoderState> oldStream;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        SoundEntry* entry = FindSoundLocked(handle);
        if (entry == nullptr) {
            return false;
        }

        if (entry->isBgm) {
            if (!nextStream) {
                return false;
            }
            StopActiveBgmLocked(false, &oldStream);
            bgmStream_ = std::move(nextStream);
            entry->loop = loop;
            entry->paused = false;
            entry->playing = !state_.paused;
            activeBgmHandle_ = handle;
            activeBgmVolume_ = entry->volume;
            bgmPausedBySystem_ = state_.paused;
            state_.currentBgmTrack = entry->resolvedPath;
            state_.bgmLooping = loop;
            state_.bgmPlaying = !state_.paused;
            state_.bgmVolume = entry->volume;
            ++state_.bgmPlayCount;
            return true;
        }

        if (!entry->clip || entry->clip->frameCount == 0) {
            return false;
        }
        // Drop any previously paused voices for this handle so re-triggering never strands
        // an orphaned paused voice that diverges from `entry->paused == false`.
        RemoveSeVoicesLocked(handle, true);
        entry->loop = loop;
        entry->paused = false;
        entry->playing = !state_.paused;
        EnqueueSeVoiceLocked(handle, entry->clip, entry->volume, entry->volume, true, loop);
        state_.lastSeTrack = entry->resolvedPath;
        state_.lastSeHandle = handle;
        state_.seVolume = entry->volume;
        ++state_.sePlayCount;
        return true;
    }
}

bool OggAudioBackend::PauseSound(int32_t handle) {
    std::lock_guard<std::mutex> lock(mutex_);
    SoundEntry* entry = FindSoundLocked(handle);
    if (entry == nullptr) {
        return false;
    }
    const bool systemPausedBgm =
        entry->isBgm && state_.paused && activeBgmHandle_ == handle && bgmPausedBySystem_;
    const bool systemPausedSe =
        !entry->isBgm && state_.paused && !entry->paused && HasUnpausedVoiceLocked(handle);
    if (!entry->playing && !systemPausedBgm && !systemPausedSe) {
        return false;
    }
    entry->playing = false;
    entry->paused = true;
    if (entry->isBgm) {
        if (activeBgmHandle_ == handle) {
            state_.bgmPlaying = false;
            bgmPausedBySystem_ = false;
        }
    } else {
        for (SeVoice& v : seVoices_) {
            if (v.handle == handle) {
                v.paused = true;
            }
        }
    }
    return true;
}

bool OggAudioBackend::ResumeSound(int32_t handle) {
    std::lock_guard<std::mutex> lock(mutex_);
    SoundEntry* entry = FindSoundLocked(handle);
    if (entry == nullptr || !entry->paused) {
        return false;
    }
    entry->paused = false;
    entry->playing = !state_.paused;
    if (entry->isBgm) {
        if (activeBgmHandle_ == handle) {
            bgmPausedBySystem_ = state_.paused;
            if (!state_.paused) {
                state_.bgmPlaying = true;
            }
        }
    } else {
        for (SeVoice& v : seVoices_) {
            if (v.handle == handle) {
                v.paused = false;
            }
        }
    }
    return true;
}

bool OggAudioBackend::StopSound(int32_t handle) {
    std::lock_guard<std::mutex> lock(mutex_);
    SoundEntry* entry = FindSoundLocked(handle);
    if (entry == nullptr) {
        return false;
    }
    entry->playing = false;
    entry->paused = false;
    if (entry->isBgm) {
        if (activeBgmHandle_ == handle) {
            StopActiveBgmLocked(false);
        }
    } else {
        RemoveSeVoicesLocked(handle);
    }
    return true;
}

bool OggAudioBackend::SetSoundVolume(int32_t handle, float volume) {
    const float clamped = ClampUnit(volume);
    std::lock_guard<std::mutex> lock(mutex_);
    SoundEntry* entry = FindSoundLocked(handle);
    if (entry == nullptr) {
        return false;
    }
    entry->volume = clamped;
    if (entry->isBgm) {
        if (activeBgmHandle_ == handle) {
            activeBgmVolume_ = clamped;
            state_.bgmVolume = clamped;
        }
    } else {
        for (SeVoice& v : seVoices_) {
            if (v.handle == handle) {
                v.baseVolume = clamped;
                v.volume = clamped;
            }
        }
        if (state_.lastSeHandle == handle) {
            state_.seVolume = clamped;
        }
    }
    return true;
}

bool OggAudioBackend::DestroySound(int32_t handle) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!state_.initialized) {
        return false;
    }
    auto it = sounds_.find(handle);
    if (it == sounds_.end()) {
        return false;
    }
    if (it->second.isBgm) {
        if (activeBgmHandle_ == handle) {
            StopActiveBgmLocked(false);
        }
    } else {
        RemoveSeVoicesLocked(handle);
    }
    sounds_.erase(it);
    PruneSeCacheLocked();
    RefreshHandleCountsLocked();
    return true;
}

bool OggAudioBackend::PlayBgm(std::string_view trackPath, bool loop) {
    if (trackPath.empty()) {
        return false;
    }
    std::shared_ptr<const std::vector<uint8_t>> bytes = ReadFileBytes(trackPath);
    if (!bytes) {
        return false;
    }
    auto nextStream = std::make_unique<BgmDecoderState>();
    if (!nextStream->Open(std::move(bytes))) {
        return false;
    }

    std::unique_ptr<BgmDecoderState> oldStream;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!state_.initialized) {
            return false;
        }
        StopActiveBgmLocked(true, &oldStream);
        bgmStream_ = std::move(nextStream);
        activeBgmHandle_ = 0;
        activeBgmVolume_ = categoryBgmVolume_;
        bgmPausedBySystem_ = state_.paused;
        state_.currentBgmTrack = std::string(trackPath);
        state_.bgmLooping = loop;
        state_.bgmPlaying = !state_.paused;
        state_.bgmVolume = categoryBgmVolume_;
        ++state_.bgmPlayCount;
    }
    return true;
}

void OggAudioBackend::StopBgm() {
    std::lock_guard<std::mutex> lock(mutex_);
    StopActiveBgmLocked(true);
}

void OggAudioBackend::PauseBgm() {
    std::lock_guard<std::mutex> lock(mutex_);
    bgmPausedBySystem_ = false;
    state_.bgmPlaying = false;
    for (auto& kv : sounds_) {
        if (kv.second.isBgm && kv.second.playing) {
            kv.second.playing = false;
            kv.second.paused = true;
        }
    }
}

void OggAudioBackend::ResumeBgm() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!state_.initialized || state_.paused) {
        return;
    }
    if (!state_.currentBgmTrack.empty() && bgmStream_ && bgmStream_->IsOpen()) {
        state_.bgmPlaying = true;
    }
    for (auto& kv : sounds_) {
        if (kv.second.isBgm && kv.second.paused) {
            kv.second.paused = false;
            kv.second.playing = true;
        }
    }
}

void OggAudioBackend::SetBgmVolume(float volume) {
    const float clamped = ClampUnit(volume);
    std::lock_guard<std::mutex> lock(mutex_);
    categoryBgmVolume_ = clamped;
    state_.bgmVolume = clamped;
    activeBgmVolume_ = clamped;
    for (auto& kv : sounds_) {
        if (kv.second.isBgm) {
            kv.second.volume = clamped;
        }
    }
}

int32_t OggAudioBackend::PlaySe(std::string_view trackPath, float volume) {
    if (trackPath.empty()) {
        return 0;
    }
    std::shared_ptr<const PcmClip> clip;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!state_.initialized) {
            return 0;
        }
        auto it = seCache_.find(std::string(trackPath));
        if (it != seCache_.end()) {
            clip = it->second.lock();
        }
    }
    if (!clip) {
        std::shared_ptr<const std::vector<uint8_t>> bytes = ReadFileBytes(trackPath);
        if (!bytes) {
            return 0;
        }
        clip = DecodeOggClipFromMemory(*bytes);
        if (!clip || clip->frameCount == 0) {
            return 0;
        }
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (!state_.initialized) {
        return 0;
    }
    PruneSeCacheLocked();
    if (auto existing = seCache_[std::string(trackPath)].lock()) {
        clip = std::move(existing);
    } else {
        seCache_[std::string(trackPath)] = clip;
    }
    const int32_t handle = AllocateUniquePositiveHandle(nextSoundHandle_, sounds_);
    const float baseVol = ClampUnit(volume);
    const float effectiveVol = baseVol * categorySeVolume_;
    EnqueueSeVoiceLocked(handle, std::move(clip), baseVol, effectiveVol, false, false);
    state_.lastSeTrack = std::string(trackPath);
    state_.lastSeHandle = handle;
    ++state_.sePlayCount;
    return handle;
}

void OggAudioBackend::StopSe(int32_t handle) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = sounds_.find(handle);
    if (it != sounds_.end() && !it->second.isBgm) {
        it->second.playing = false;
        it->second.paused = false;
    }
    RemoveSeVoicesLocked(handle);
}

void OggAudioBackend::StopAllSe() {
    std::lock_guard<std::mutex> lock(mutex_);
    seVoices_.clear();
    for (auto& kv : sounds_) {
        if (!kv.second.isBgm) {
            kv.second.playing = false;
            kv.second.paused = false;
        }
    }
}

void OggAudioBackend::SetSeVolume(float volume) {
    const float clamped = ClampUnit(volume);
    std::lock_guard<std::mutex> lock(mutex_);
    categorySeVolume_ = clamped;
    state_.seVolume = clamped;
    for (auto& kv : sounds_) {
        if (!kv.second.isBgm) {
            kv.second.volume = clamped;
        }
    }
    for (SeVoice& v : seVoices_) {
        v.volume = v.isHandleBound ? clamped : (v.baseVolume * clamped);
    }
}

void OggAudioBackend::SetMuted(bool muted) {
    std::lock_guard<std::mutex> lock(mutex_);
    state_.muted = muted;
}

void OggAudioBackend::PauseAll() {
    std::lock_guard<std::mutex> lock(mutex_);
    state_.paused = true;
    if (state_.bgmPlaying) {
        bgmPausedBySystem_ = true;
    }
    state_.bgmPlaying = false;
    for (auto& kv : sounds_) {
        if (kv.second.isBgm && kv.second.playing) {
            kv.second.playing = false;
        }
    }
}

void OggAudioBackend::ResumeAll() {
    std::lock_guard<std::mutex> lock(mutex_);
    state_.paused = false;
    if (state_.initialized && bgmPausedBySystem_ && !state_.currentBgmTrack.empty() &&
        bgmStream_ && bgmStream_->IsOpen()) {
        state_.bgmPlaying = true;
        if (activeBgmHandle_ > 0) {
            auto it = sounds_.find(activeBgmHandle_);
            if (it != sounds_.end() && !it->second.paused) {
                it->second.playing = true;
            }
        }
    }
    if (state_.initialized) {
        for (const SeVoice& v : seVoices_) {
            if (!v.paused && v.handle > 0) {
                auto it = sounds_.find(v.handle);
                if (it != sounds_.end() && !it->second.isBgm && !it->second.paused) {
                    it->second.playing = true;
                }
            }
        }
    }
    bgmPausedBySystem_ = false;
}

AudioStateSnapshot OggAudioBackend::Snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
}

void OggAudioBackend::SetDuckGain(float gain) {
    std::lock_guard<std::mutex> lock(mutex_);
    duckGain_ = ClampUnit(gain);
}

bool OggAudioBackend::HasActivePlayback() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!state_.initialized || state_.paused) {
        return false;
    }
    if (state_.bgmPlaying) {
        return true;
    }
    return std::any_of(
        seVoices_.begin(),
        seVoices_.end(),
        [](const SeVoice& v) { return !v.paused; });
}

size_t OggAudioBackend::ActiveSeVoiceCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return seVoices_.size();
}

size_t OggAudioBackend::CachedSeClipCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t count = 0;
    for (const auto& kv : seCache_) {
        if (!kv.second.expired()) {
            ++count;
        }
    }
    return count;
}

void OggAudioBackend::RenderFrames(int16_t* outInterleavedStereo, size_t frameCount) {
    if (outInterleavedStereo == nullptr || frameCount == 0) {
        return;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (!state_.initialized || state_.paused) {
        std::fill_n(outInterleavedStereo, frameCount * 2, int16_t{0});
        return;
    }

    const float masterGain = state_.muted ? 0.0f : duckGain_;
    std::array<float, kMixBlockFrames * 2> mixBuf{};
    size_t offset = 0;

    while (offset < frameCount) {
        const size_t chunk = std::min(frameCount - offset, kMixBlockFrames);
        std::fill_n(mixBuf.data(), chunk * 2, 0.0f);

        if (state_.bgmPlaying && bgmStream_ && bgmStream_->IsOpen()) {
            const float bgmGain =
                (activeBgmHandle_ > 0 ? activeBgmVolume_ : categoryBgmVolume_) * masterGain;
            bool reachedEof = false;
            bgmStream_->MixInto(mixBuf.data(), chunk, bgmGain, state_.bgmLooping, reachedEof);
            if (reachedEof) {
                StopActiveBgmLocked(false);
            }
        }

        for (auto it = seVoices_.begin(); it != seVoices_.end();) {
            if (it->MixInto(mixBuf.data(), chunk, masterGain)) {
                const int32_t finishedHandle = it->handle;
                it = seVoices_.erase(it);
                if (finishedHandle > 0 && !HasUnpausedVoiceLocked(finishedHandle)) {
                    auto sIt = sounds_.find(finishedHandle);
                    if (sIt != sounds_.end() && !sIt->second.isBgm && !sIt->second.paused) {
                        sIt->second.playing = false;
                    }
                }
            } else {
                ++it;
            }
        }

        if (masterGain == 0.0f) {
            std::fill_n(outInterleavedStereo + offset * 2, chunk * 2, int16_t{0});
        } else {
            for (size_t i = 0; i < chunk * 2; ++i) {
                outInterleavedStereo[offset * 2 + i] = FloatToInt16(mixBuf[i]);
            }
        }
        offset += chunk;
    }
}

} // namespace inotia4::bridge::audio
