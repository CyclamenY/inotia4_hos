#include "runtime/frame_pacing.h"

#include <algorithm>
#include <iomanip>
#include <sstream>

namespace inotia4::runtime {

SteadyClock::time_point ComputeNextWakeDeadline(
    SteadyClock::time_point prevWakeTarget,
    SteadyClock::time_point now,
    bool gameRunning) {
    const auto interval = gameRunning ? kRunningPollInterval : kIdleRenderInterval;
    if (prevWakeTarget == SteadyClock::time_point{}) {
        return now + interval;
    }
    const auto candidate = prevWakeTarget + interval;
    if (candidate <= now) {
        return now + interval;
    }
    return candidate;
}

void SwapMetricsTracker::RecordSwap(SteadyClock::time_point now) {
    while (!window_.empty() && now >= window_.front().timestamp &&
           (now - window_.front().timestamp) > kSwapFpsWindow) {
        window_.pop_front();
    }
    const bool continuous =
        hasLastSwap_ && !window_.empty() && now >= window_.back().timestamp;
    window_.push_back(Sample{now, continuous});
    hasLastSwap_ = true;
    ++totalSwaps_;
}

void SwapMetricsTracker::ResetWindow() {
    hasLastSwap_ = false;
}

SwapMetricsSnapshot SwapMetricsTracker::Snapshot(SteadyClock::time_point now) const {
    SwapMetricsSnapshot out;
    out.totalSwaps = totalSwaps_;

    if (window_.empty()) {
        return out;
    }
    const auto& newest = window_.back().timestamp;
    if (now < newest || (now - newest) > kSwapFpsWindow) {
        return out;
    }

    double sumMs = 0.0;
    double maxMs = 0.0;
    size_t intervalCount = 0;
    bool havePrevInWindow = false;
    SteadyClock::time_point prevTs{};

    for (const auto& sample : window_) {
        if (sample.timestamp > now || (now - sample.timestamp) > kSwapFpsWindow) {
            continue;
        }
        if (havePrevInWindow && sample.continuousFromPrev && sample.timestamp >= prevTs) {
            const double dtMs = std::chrono::duration<double, std::milli>(
                sample.timestamp - prevTs).count();
            if (dtMs > 0.0) {
                sumMs += dtMs;
                maxMs = std::max(maxMs, dtMs);
                ++intervalCount;
            }
        }
        prevTs = sample.timestamp;
        havePrevInWindow = true;
    }

    if (intervalCount > 0 && sumMs > 0.0) {
        out.avgIntervalMs = sumMs / static_cast<double>(intervalCount);
        out.maxIntervalMs = maxMs;
        out.swapFps = 1000.0 / out.avgIntervalMs;
    }
    return out;
}

std::string FormatSwapMetricsSummary(const SwapMetricsSnapshot& swapMetrics) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(1);
    oss << "swapFps=" << swapMetrics.swapFps;
    if (swapMetrics.avgIntervalMs > 0.0) {
        oss << " (" << swapMetrics.avgIntervalMs << "/" << swapMetrics.maxIntervalMs << "ms)";
    }
    oss << " swaps=" << swapMetrics.totalSwaps;
    return oss.str();
}

} // namespace inotia4::runtime
