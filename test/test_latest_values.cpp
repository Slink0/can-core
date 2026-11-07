#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <thread>
#include <vector>
#include "can_core_pkg/latest_value.hpp"
#include "can_core_pkg/types.hpp"

using can_core::LatestValue;

struct Quad{ uint64_t a, b, c, d; };

TEST(LatestValue, NoTornReadsUnderContention){
    LatestValue<Quad> lv;

    std::atomic<bool> stop = false;
    std::atomic<uint64_t> torn = 0 , backwards = 0, good_reads = 0;

    std::thread writer([&]{
            for(uint64_t i = 1; !stop.load(std::memory_order_relaxed); i++) lv.write({i,i,i,i});
        }
    );

    std::vector<std::thread> readers;
    for(int r = 0; r < 3; r++){
        readers.emplace_back([&]{
                uint64_t last = 0;
                Quad q{};
                uint64_t seq = 0;
                while (!stop.load(std::memory_order_relaxed)) {
                    if (!lv.read(q, seq)) continue;              // retries ran out: allowed, not a failure
                    if (q.a != q.b || q.b != q.c || q.c != q.d) torn.fetch_add(1);
                    if (q.a < last) backwards.fetch_add(1);
                    last = q.a;
                    good_reads.fetch_add(1, std::memory_order_relaxed);
                }
            });
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        stop = true;
        writer.join();
        for (auto& t : readers) t.join();

        EXPECT_EQ(torn.load(), 0u);         // never half of one write and half of another
        EXPECT_EQ(backwards.load(), 0u);    // a reader never sees an older value after a newer one
        EXPECT_GT(good_reads.load(), 0u);   // the test actually exercised something
    }
