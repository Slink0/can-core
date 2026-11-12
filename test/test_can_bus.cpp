#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>
#include <net/if.h>
#include <sys/socket.h>
#include <unistd.h>
#include <linux/can.h>
#include <linux/can/raw.h>
#include <cstring>
#include "can_core_pkg/can_bus.hpp"

using namespace can_core;
using namespace std::chrono_literals;

// AI:GENRATED TEST SCRIPT

// A plain raw socket on vcan0, standing in for "another device on the bus"
struct Peer {
    int fd = -1;
    Peer() {
        fd = ::socket(PF_CAN, SOCK_RAW, CAN_RAW);
        sockaddr_can a{}; a.can_family = AF_CAN; a.can_ifindex = int(if_nametoindex("vcan0"));
        ::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a));
        timeval tv{0, 200'000}; ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    }
    ~Peer() { if (fd >= 0) ::close(fd); }
    void send(canid_t id, std::initializer_list<uint8_t> data = {}) {
        can_frame f{}; f.can_id = id; f.len = uint8_t(data.size());
        std::copy(data.begin(), data.end(), f.data);
        ASSERT_EQ(::write(fd, &f, sizeof(f)), ssize_t(sizeof(f)));
    }
    bool recv(can_frame& f) { return ::read(fd, &f, sizeof(f)) == ssize_t(sizeof(f)); }
};

// Collects whatever a subscription receives (a mutex is fine here: test code only)
struct Collector {
    std::mutex m;
    std::vector<RxFrame> frames;
    static void cb(void* ctx, const RxFrame& rx) {
        auto* self = static_cast<Collector*>(ctx);
        std::lock_guard<std::mutex> lock(self->m);
        self->frames.push_back(rx);
    }
    size_t size() { std::lock_guard<std::mutex> lock(m); return frames.size(); }
};

template <class Pred>
bool wait_for(Pred p, std::chrono::milliseconds timeout = 500ms) {
    const auto end = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < end) { if (p()) return true; std::this_thread::sleep_for(1ms); }
    return p();
}

class CanBusTest : public ::testing::Test {
protected:
    void SetUp() override {
        if (if_nametoindex("vcan0") == 0) GTEST_SKIP() << "vcan0 not available";
        CanBusOptions o; o.ifname = "vcan0";
        bus = std::make_unique<CanBus>(o);
        std::string err;
        ASSERT_TRUE(bus->start(&err)) << err;
    }
    std::unique_ptr<CanBus> bus;
    Peer peer;
};

TEST_F(CanBusTest, DeliversOnlySubscribedIds) {
    Collector c;
    const auto id = bus->subscribe(0x200, 0x7F8, &Collector::cb, &c);
    ASSERT_TRUE(id.valid());

    peer.send(0x201, {1, 2, 3});
    peer.send(0x301, {9});                                   // outside the range

    ASSERT_TRUE(wait_for([&] { return c.size() == 1; }));
    std::this_thread::sleep_for(50ms);                       // give a wrong delivery time to show up
    ASSERT_EQ(c.size(), 1u);
    EXPECT_EQ(c.frames[0].frame.can_id, 0x201u);
    EXPECT_EQ(c.frames[0].frame.data[2], 3);
    EXPECT_GT(c.frames[0].kernel_time_stamp_ns, 0);
    EXPECT_GT(c.frames[0].mono_stamp_ns, 0);
}

TEST_F(CanBusTest, NoCallbacksAfterUnsubscribe) {
    Collector c;
    auto id = bus->subscribe(0x200, 0x7F8, &Collector::cb, &c);
    bus->unsubscribe(id);
    peer.send(0x201);
    std::this_thread::sleep_for(50ms);
    EXPECT_EQ(c.size(), 0u);
}

TEST_F(CanBusTest, SendReachesTheBus) {
    can_frame f{}; f.can_id = 0x101; f.len = 1; f.data[0] = 0xC1;
    const SendResults r = bus->send(f);
    EXPECT_EQ(r, SendResults::success) << std::strerror(errno);
    can_frame got{};
    ASSERT_TRUE(peer.recv(got));
    EXPECT_EQ(got.can_id, 0x101u);
    EXPECT_EQ(got.data[0], 0xC1);
    EXPECT_EQ(bus->stats().tx_frame, 1u);
}

TEST_F(CanBusTest, StopIsFast) {
    const auto t0 = std::chrono::steady_clock::now();
    bus->stop();
    EXPECT_LT(std::chrono::steady_clock::now() - t0, 50ms);  // wake() works; no 100 ms timeout wait
}
