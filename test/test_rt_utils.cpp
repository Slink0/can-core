// Tests for rt_utils: make_realtime, lock_memory, prefault_stack, now_mono_ns, PeriodicTask.
//
// These run WITH or WITHOUT real-time permissions:
//  - without rtprio permission, make_realtime() must fall back with a warning (not fail);
//  - timing bounds are deliberately loose so a busy desktop or CI machine still passes.
// For real jitter numbers, run on the Pi with permissions and read the printed stats.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <iostream>
#include <string>
#include <thread>

#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>

#include "can_core_pkg/rt_utils.hpp"

using namespace std::chrono_literals;
using can_core::PeriodicTask;

namespace {

// Shared state for PeriodicTask callbacks
struct Counter {
    std::atomic<int> ticks{0};
    std::atomic<void*> seen_ctx{nullptr};
    std::atomic<int> sleep_us{0};   // > 0 makes each tick take this long (to force overruns)
};

void tick(void* ctx) {
    auto* c = static_cast<Counter*>(ctx);
    c->seen_ctx.store(ctx, std::memory_order_relaxed);
    c->ticks.fetch_add(1, std::memory_order_relaxed);
    const int us = c->sleep_us.load(std::memory_order_relaxed);
    if (us > 0) std::this_thread::sleep_for(std::chrono::microseconds(us));
}

PeriodicTask::Options opts_ms(int period_ms) {
    PeriodicTask::Options o;
    o.period = std::chrono::milliseconds(period_ms);
    o.priority = 75;
    o.cpu = -1;
    return o;
}

}  // namespace

// ───────────────────────── now_mono_ns ─────────────────────────

TEST(NowMonoNs, IncreasesAndTracksRealTime) {
    const int64_t t0 = can_core::now_mono_ns();
    std::this_thread::sleep_for(20ms);
    const int64_t t1 = can_core::now_mono_ns();
    EXPECT_GT(t1, t0);
    const int64_t elapsed_ms = (t1 - t0) / 1'000'000;
    EXPECT_GE(elapsed_ms, 19);    // slept at least ~20 ms
    EXPECT_LT(elapsed_ms, 500);   // and not absurdly long
}

// ───────────────────────── make_realtime ─────────────────────────
// Run in a separate thread so the test runner's own thread is never changed.

TEST(MakeRealtime, SucceedsOrWarnsWithoutPermission) {
    can_core::RtResults r;
    int policy = -1, prio = -1;
    std::thread t([&] {
        r = can_core::make_realtime(10);
        sched_param sp{};
        pthread_getschedparam(pthread_self(), &policy, &sp);
        prio = sp.sched_priority;
    });
    t.join();

    if (r.realtime) {
        EXPECT_EQ(policy, SCHED_FIFO);
        EXPECT_EQ(prio, 10);
        std::cout << "[info] SCHED_FIFO granted\n";
    } else {
        EXPECT_FALSE(r.warning.empty()) << "no real-time and no warning";
        EXPECT_EQ(policy, SCHED_OTHER) << "thread should stay on the normal policy";
        std::cout << "[info] no real-time permission: " << r.warning << "\n";
    }
}

TEST(MakeRealtime, PinsToCpu0) {
    can_core::RtResults r;
    int cpu_after = -1;
    std::thread t([&] {
        r = can_core::make_realtime(10, /*cpu=*/0);
        std::this_thread::sleep_for(1ms);   // give the scheduler a chance to move us
        cpu_after = sched_getcpu();
    });
    t.join();

    EXPECT_TRUE(r.pinned) << r.warning;      // pinning normally needs no special permission
    if (r.pinned) {
        EXPECT_EQ(cpu_after, 0);
    }
}

TEST(MakeRealtime, BadCpuReportsWarning) {
    can_core::RtResults r;
    std::thread t([&] { r = can_core::make_realtime(10, CPU_SETSIZE - 1); });   // core 1023: not present
    t.join();
    EXPECT_FALSE(r.pinned);
    EXPECT_FALSE(r.warning.empty());
}

// ───────────────────────── lock_memory / prefault_stack ─────────────────────────

TEST(LockMemory, SucceedsOrWarns) {
    std::string warning;
    const bool ok = can_core::lock_memory(&warning);
    if (ok) {
        std::cout << "[info] memory locked\n";
        ::munlockall();   // tidy up: don't leave the whole test process locked
    } else {
        EXPECT_FALSE(warning.empty());
        std::cout << "[info] mlockall not permitted: " << warning << "\n";
    }
}

TEST(PrefaultStack, DoesNotCrash) {
    std::thread t([] { can_core::prefault_stack(); });
    t.join();
    SUCCEED();
}

// ───────────────────────── PeriodicTask ─────────────────────────

TEST(PeriodicTask, RunsAtRequestedRate) {
    Counter c;
    PeriodicTask task;
    std::string err;
    ASSERT_TRUE(task.start(opts_ms(2), &tick, &c, &err)) << err;   // 500 Hz
    std::this_thread::sleep_for(1s);
    task.stop();

    const auto s = task.stats();
    std::cout << "[info] 500 Hz for 1 s: cycles=" << s.cycles << " overruns=" << s.overruns
              << " max_jitter=" << s.max_jitter_ns / 1000 << " us"
              << " max_runtime=" << s.max_runtime_ns / 1000 << " us"
              << " realtime=" << task.is_realtime() << "\n";

    EXPECT_EQ(static_cast<uint64_t>(c.ticks.load()), s.cycles);
    EXPECT_GE(s.cycles, 400u);   // loose: a loaded machine may miss some
    EXPECT_LE(s.cycles, 502u);   // absolute deadlines: can never run FASTER than the rate
}

TEST(PeriodicTask, PassesCtxToCallback) {
    Counter c;
    PeriodicTask task;
    ASSERT_TRUE(task.start(opts_ms(2), &tick, &c));
    std::this_thread::sleep_for(20ms);
    task.stop();
    EXPECT_EQ(c.seen_ctx.load(), static_cast<void*>(&c));
}

TEST(PeriodicTask, CountsOverruns) {
    Counter c;
    c.sleep_us = 3000;                       // each tick takes 3 ms...
    PeriodicTask task;
    ASSERT_TRUE(task.start(opts_ms(2), &tick, &c));   // ...with a 2 ms period
    std::this_thread::sleep_for(300ms);
    task.stop();

    const auto s = task.stats();
    EXPECT_GT(s.overruns, 0u);
    EXPECT_GE(s.max_runtime_ns, 3'000'000);
    // Resync means no catch-up bursts: at 3 ms per tick, 300 ms allows ~100 ticks, not 150
    EXPECT_LE(s.cycles, 110u);
}

TEST(PeriodicTask, StopIsPrompt) {
    Counter c;
    PeriodicTask task;
    ASSERT_TRUE(task.start(opts_ms(2), &tick, &c));
    std::this_thread::sleep_for(20ms);

    const auto t0 = std::chrono::steady_clock::now();
    task.stop();
    EXPECT_LT(std::chrono::steady_clock::now() - t0, 50ms);   // returns within about one period

    const int after_stop = c.ticks.load();
    std::this_thread::sleep_for(20ms);
    EXPECT_EQ(c.ticks.load(), after_stop) << "callback ran after stop()";
}

TEST(PeriodicTask, StopTwiceIsHarmless) {
    Counter c;
    PeriodicTask task;
    ASSERT_TRUE(task.start(opts_ms(2), &tick, &c));
    task.stop();
    task.stop();
    SUCCEED();
}

TEST(PeriodicTask, StartWhileRunningFails) {
    Counter c;
    PeriodicTask task;
    ASSERT_TRUE(task.start(opts_ms(2), &tick, &c));
    EXPECT_FALSE(task.start(opts_ms(2), &tick, &c));
    task.stop();
}

TEST(PeriodicTask, CanRestartAfterStop) {
    Counter c;
    PeriodicTask task;
    ASSERT_TRUE(task.start(opts_ms(2), &tick, &c));
    std::this_thread::sleep_for(20ms);
    task.stop();

    const int before = c.ticks.load();
    ASSERT_TRUE(task.start(opts_ms(2), &tick, &c));
    std::this_thread::sleep_for(20ms);
    task.stop();
    EXPECT_GT(c.ticks.load(), before);
}

TEST(PeriodicTask, DestructorStopsTask) {
    Counter c;
    {
        PeriodicTask task;
        ASSERT_TRUE(task.start(opts_ms(2), &tick, &c));
        std::this_thread::sleep_for(20ms);
    }   // destructor runs here and must join the thread
    const int after = c.ticks.load();
    std::this_thread::sleep_for(20ms);
    EXPECT_EQ(c.ticks.load(), after) << "callback ran after the task was destroyed";
}
