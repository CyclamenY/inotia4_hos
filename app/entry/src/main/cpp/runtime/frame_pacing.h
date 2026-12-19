#ifndef INOTIA4_RUNTIME_FRAME_PACING_H_
#define INOTIA4_RUNTIME_FRAME_PACING_H_

#include <chrono>
#include <cstdint>
#include <deque>
#include <string>

namespace inotia4::runtime {

inline constexpr auto kRunningPollInterval = std::chrono::milliseconds(4);
inline constexpr auto kIdleRenderInterval = std::chrono::milliseconds(16);
inline constexpr auto kSwapFpsWindow = std::chrono::milliseconds(1000);

using SteadyClock = std::chrono::steady_clock;

// Computes the next monotonic wake deadline for EglRenderer::RenderLoop.
// While the game is running, polls on a 4ms grid to bound timer quantization
// jitter; while idle/fallback, stays at 16ms. If the current frame overran the
// previous deadline, resyncs from `now` so the loop does not burst catch-up ticks.
SteadyClock::time_point ComputeNextWakeDeadline(
    SteadyClock::time_point prevWakeTarget,
    SteadyClock::time_point now,
    bool gameRunning);

struct SwapMetricsSnapshot {
    double swapFps = 0.0;
    double avgIntervalMs = 0.0;
    double maxIntervalMs = 0.0;
    uint64_t totalSwaps = 0;
};

// Tracks real eglSwapBuffers presentations over a rolling 1s window.
// Thread-unsafe by itself; callers synchronize externally (e.g. GameRuntimeHost).
class SwapMetricsTracker {
public:
    void RecordSwap(SteadyClock::time_point now);
    void ResetWindow();
    SwapMetricsSnapshot Snapshot(SteadyClock::time_point now) const;

private:
    struct Sample {
        SteadyClock::time_point timestamp;
        bool continuousFromPrev = false;
    };

    std::deque<Sample> window_;
    bool hasLastSwap_ = false;
    uint64_t totalSwaps_ = 0;
};

std::string FormatSwapMetricsSummary(const SwapMetricsSnapshot& swapMetrics);

} // namespace inotia4::runtime

#endif // INOTIA4_RUNTIME_FRAME_PACING_H_
