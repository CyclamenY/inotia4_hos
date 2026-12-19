#include <gtest/gtest.h>

#include <chrono>

#include "runtime/frame_pacing.h"

namespace {

using inotia4::runtime::ComputeNextWakeDeadline;
using inotia4::runtime::FormatSwapMetricsSummary;
using inotia4::runtime::SteadyClock;
using inotia4::runtime::SwapMetricsSnapshot;
using inotia4::runtime::SwapMetricsTracker;

TEST(FramePacingTest, AlignsRunningLoopTo4msGridAndResyncsAfterSlowFrame) {
    const auto t0 = SteadyClock::time_point(std::chrono::milliseconds(1000));

    // Initial schedule starts one 4ms poll ahead of now.
    const auto wake1 = ComputeNextWakeDeadline(SteadyClock::time_point{}, t0, true);
    EXPECT_EQ(wake1, t0 + std::chrono::milliseconds(4));

    // An idle poll that finishes in 1ms keeps the exact 4ms grid from prevWakeTarget.
    const auto t1 = t0 + std::chrono::milliseconds(5);
    const auto wake2 = ComputeNextWakeDeadline(wake1, t1, true);
    EXPECT_EQ(wake2, wake1 + std::chrono::milliseconds(4));

    // A slow draw + eglSwapBuffers overruns wake2 (arriving at t0 + 25ms):
    // resync from `now` instead of bursting catch-up ticks in the past.
    const auto tSlow = t0 + std::chrono::milliseconds(25);
    const auto wake3 = ComputeNextWakeDeadline(wake2, tSlow, true);
    EXPECT_EQ(wake3, tSlow + std::chrono::milliseconds(4));

    // When the game is not running (fallback render mode), stay on 16ms cadence.
    const auto wakeIdle = ComputeNextWakeDeadline(SteadyClock::time_point{}, tSlow, false);
    EXPECT_EQ(wakeIdle, tSlow + std::chrono::milliseconds(16));
}

TEST(FramePacingTest, TracksRealSwapFpsIntervalsWindowExpiryAndPauseReset) {
    SwapMetricsTracker tracker;
    const auto base = SteadyClock::time_point(std::chrono::milliseconds(10000));

    EXPECT_EQ(tracker.Snapshot(base).totalSwaps, 0u);
    EXPECT_DOUBLE_EQ(tracker.Snapshot(base).swapFps, 0.0);

    // Record swaps at 0, +40, +90, +150ms -> intervals 40, 50, 60 -> avg 50ms -> 20.0 FPS.
    tracker.RecordSwap(base);
    tracker.RecordSwap(base + std::chrono::milliseconds(40));
    tracker.RecordSwap(base + std::chrono::milliseconds(90));
    tracker.RecordSwap(base + std::chrono::milliseconds(150));

    const auto snap1 = tracker.Snapshot(base + std::chrono::milliseconds(150));
    EXPECT_EQ(snap1.totalSwaps, 4u);
    EXPECT_NEAR(snap1.swapFps, 20.0, 0.01);
    EXPECT_NEAR(snap1.avgIntervalMs, 50.0, 0.01);
    EXPECT_NEAR(snap1.maxIntervalMs, 60.0, 0.01);

    // After >1000ms without swaps (static scene), windowed FPS decays to 0 while totalSwaps stays.
    const auto snapStale = tracker.Snapshot(base + std::chrono::milliseconds(1200));
    EXPECT_EQ(snapStale.totalSwaps, 4u);
    EXPECT_DOUBLE_EQ(snapStale.swapFps, 0.0);
    EXPECT_DOUBLE_EQ(snapStale.maxIntervalMs, 0.0);

    // Simulate background pause -> ResetWindow prevents the pause gap from inflating maxIntervalMs.
    tracker.ResetWindow();
    const auto resume = base + std::chrono::milliseconds(8000);
    tracker.RecordSwap(resume);
    tracker.RecordSwap(resume + std::chrono::milliseconds(55));
    tracker.RecordSwap(resume + std::chrono::milliseconds(110));

    const auto snapResume = tracker.Snapshot(resume + std::chrono::milliseconds(110));
    EXPECT_EQ(snapResume.totalSwaps, 7u);
    EXPECT_NEAR(snapResume.avgIntervalMs, 55.0, 0.01);
    EXPECT_NEAR(snapResume.maxIntervalMs, 55.0, 0.01);
    EXPECT_NEAR(snapResume.swapFps, 1000.0 / 55.0, 0.05);
}

TEST(FramePacingTest, FormatsSwapMetricsSummaryWithAndWithoutIntervals) {
    SwapMetricsSnapshot active{};
    active.swapFps = 23.49;
    active.avgIntervalMs = 42.57;
    active.maxIntervalMs = 46.12;
    active.totalSwaps = 85;

    EXPECT_EQ(
        FormatSwapMetricsSummary(active),
        "swapFps=23.5 (42.6/46.1ms) swaps=85");

    SwapMetricsSnapshot idle{};
    EXPECT_EQ(
        FormatSwapMetricsSummary(idle),
        "swapFps=0.0 swaps=0");
}

} // namespace
