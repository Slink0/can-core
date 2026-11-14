#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>

namespace can_core{

    struct RtResults{
        bool realtime = false;  // got SCHED FIFO
        bool pinned = false;    // Got pinned to the requested can core
        std::string warning;    // Should be empty if everything works
    };

    struct PeriodicStats{
        uint64_t cycles = 0, overruns = 0;
        int64_t max_jitter_ns = 0, max_runtime_ns = 0;
    };

    RtResults make_realtime(int priority, int cpu = -1);    // Acts on the calling thread
    bool lock_memory(std::string* warning = nullptr);   // Invoked once on startup
    void prefault_stack() noexcept;                         // Called once per realtime thread at its start
    int64_t now_mono_ns() noexcept;                         // Shared monotonic clock

    class PeriodicTask{
        public:
            using Fn = void(*)(void* constext);
            struct Options{
                std::chrono::nanoseconds period{2'000'000};    // 2ms/500Hz
                int priority = -1;
                int cpu = -1;                           // Keep at -1 or else
            };

            // PeriodicTask constructor
            PeriodicTask() = default;

            // PeriodicTask destructor
            ~PeriodicTask() { stop(); }

            // Copy constructor and operator overload
            PeriodicTask(const PeriodicTask&) = delete;
            PeriodicTask& operator=(const PeriodicTask&) = delete;


            bool start(const Options& opts, Fn fn, void* context, std::string* error = nullptr);
            void stop();
            PeriodicStats stats() const noexcept;
            bool is_realtime() const noexcept {return realtime_.load(std::memory_order_relaxed);};

        private:
            void loop();

            Options opts_;
            Fn fn_ = nullptr;
            std::thread thread_;
            void* context_;
            std::atomic<bool> running_ = false;
            std::atomic<bool> realtime_ = false;
            std::atomic<uint64_t> cycles_ = 0, overruns_ = 0;
            std::atomic<int64_t> max_jitter_ns_ = 0, max_runtime_ns_ = 0;
    };

}
