#include <cerrno>
#include <cstring>
#include <ctime>
#include <pthread.h>
#include <atomic>
#include <sched.h>
#include <cstdint>
#include <system_error>
#include <sys/mman.h>
#include <can_core_pkg/rt_utils.hpp>

namespace can_core{
    // timing helper functions
    namespace{
        constexpr int64_t kNsPerSec = 1'000'000'000;
        int64_t to_ns(const timespec& t){return int64_t(t.tv_sec) * kNsPerSec + t.tv_nsec;};
        timespec from_ns(int64_t ns){return {time_t(ns/kNsPerSec), long(ns % kNsPerSec)};};

        void update_max(std::atomic<int64_t>& current_max, int64_t candidate){
            if(candidate > current_max.load(std::memory_order_relaxed)){
                current_max.store(candidate, std::memory_order_relaxed);
            }
        }
    }

    int64_t now_mono_ns() noexcept{
        timespec ts;
        ::clock_gettime(CLOCK_MONOTONIC, &ts);
        return to_ns(ts);
    }

    // Sets real time scheduling policy to SCHED_FIFO, and pins the thread to a specific CPU core
    RtResults make_realtime(int priority, int cpu){
        RtResults ret;
        sched_param sp{};
        sp.sched_priority = priority;

        const int err = ::pthread_setschedparam(::pthread_self(), SCHED_FIFO, &sp);
        if(err == 0){
            ret.realtime = true;
        }
        else{
            ret.warning = std::string("FIFO Scheduling policy failed: ") + std::strerror(err);
        }

        if(cpu >= 0){
            cpu_set_t set;
            CPU_ZERO(&set);
            CPU_SET(cpu, &set);
            const int affinity = ::pthread_setaffinity_np(::pthread_self(), sizeof(set), &set);
            if(affinity == 0){
                ret.pinned = true;
            }
            else{
                ret.warning += (ret.warning.empty() ? "" : "; ") + std::string("affinity: ") + std::strerror(affinity);
            }
        }
        return ret;
    }

    // Lock all current and future allocations
    bool lock_memory(std::string* warning){
        if(::mlockall(MCL_CURRENT | MCL_FUTURE) == 0){
            return true;
        }
        if(warning){
            *warning = std::string("mlockall:") + std::strerror(errno);
        }

        return false;
    }

    // Touches 64KB of stack so the first deep function call doesn't fault
    void prefault_stack() noexcept{
        volatile unsigned char buf[64 *1024];
        // Touch one byte per page
        for(std::size_t i = 0; i < sizeof(buf); i += 4069){
            buf[i] = 0;
        }
    }

    bool PeriodicTask::start(const Options& opts, Fn fn, void* context, std::string* error){
        if (running_.load(std::memory_order_acquire)){
            return false;
        }
        opts_ = opts;
        fn_ = fn;
        context_ = context;
        running_.store(true, std::memory_order_release);
        try{
            thread_ = std::thread(&PeriodicTask::loop, this);
        }catch(const std::system_error& e){
            running_.store(false, std::memory_order_release);
            if(error){
                *error = std::string("Thread: ") + e.what();
            }
            return false;
        }
        return true;
    }

    void PeriodicTask::stop(){
        running_.store(false, std::memory_order_release);
        if(std::this_thread::get_id() == thread_.get_id()){     // Prevent self joining
            return;
        }
        if(thread_.joinable()){
            thread_.join();
        };
    }

    void PeriodicTask::loop(){
        realtime_.store(make_realtime(opts_.priority, opts_.cpu).realtime, std::memory_order_relaxed);
        prefault_stack();

        const int64_t period = opts_.period.count();
        int64_t deadline = now_mono_ns();

        while(running_.load(std::memory_order_acquire)){
            deadline += period;
            const timespec next = from_ns(deadline);
            while(::clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, nullptr) == EINTR){};

            const int64_t woke = now_mono_ns();
            update_max(max_jitter_ns_, woke - deadline);    // Wake up lateness

            fn_(context_);

            const int64_t done = now_mono_ns();
            update_max(max_runtime_ns_, done - woke);
            cycles_.fetch_add(1, std::memory_order_relaxed);

            if(done - deadline > period){
                overruns_.fetch_add(1, std::memory_order_relaxed);
                deadline = done;
            }
        }
    }

    PeriodicStats PeriodicTask::stats() const noexcept {
        PeriodicStats s;
        s.cycles = cycles_.load(std::memory_order_relaxed);
        s.overruns = overruns_.load(std::memory_order_relaxed);
        s.max_jitter_ns = max_jitter_ns_.load(std::memory_order_relaxed);
        s.max_runtime_ns = max_runtime_ns_.load(std::memory_order_relaxed);
        return s;
    }






}
