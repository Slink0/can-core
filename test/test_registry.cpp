// Tests for can_core::acquire() (CanBusRegistry).
// Needs vcan0 (and vcan1 for one test). Tests skip, not fail, when an interface is missing:
//   sudo modprobe vcan
//   sudo ip link add dev vcan0 type vcan && sudo ip link set up vcan0
//   sudo ip link add dev vcan1 type vcan && sudo ip link set up vcan1   # optional

#include <gtest/gtest.h>

#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <net/if.h>
#include <linux/can.h>

#include "can_core_pkg/can_bus_registry.hpp"

using can_core::CanBus;
using can_core::CanBusOptions;

namespace {

bool iface_exists(const char* name) { return if_nametoindex(name) != 0; }

CanBusOptions opts_for(const std::string& ifname) {
    CanBusOptions o;
    o.ifname = ifname;
    return o;
}

// Number of file descriptors this process has open right now
size_t open_fd_count() {
    size_t n = 0;
    for ([[maybe_unused]] const auto& e : std::filesystem::directory_iterator("/proc/self/fd")) ++n;
    return n;
}

}  // namespace

class RegistryTest : public ::testing::Test {
protected:
    void SetUp() override {
        if (!iface_exists("vcan0")) GTEST_SKIP() << "vcan0 not available";
    }
};

// Two acquires of the same interface must return the very same bus
TEST_F(RegistryTest, SameInterfaceSharesOneBus) {
    std::string err;
    auto a = can_core::acquire(opts_for("vcan0"), &err);
    ASSERT_NE(a, nullptr) << err;
    auto b = can_core::acquire(opts_for("vcan0"), &err);
    ASSERT_NE(b, nullptr) << err;
    EXPECT_EQ(a.get(), b.get());
    EXPECT_EQ(a.use_count(), 2);
}

// The bus is destroyed (thread joined, socket closed) when the LAST owner releases it,
// not before
TEST_F(RegistryTest, LastReleaseShutsDownBus) {
    auto a = can_core::acquire(opts_for("vcan0"));
    auto b = can_core::acquire(opts_for("vcan0"));
    ASSERT_NE(a, nullptr);
    std::weak_ptr<CanBus> watcher = a;   // observes without keeping it alive

    a.reset();
    EXPECT_FALSE(watcher.expired()) << "bus died while b still holds it";

    b.reset();
    EXPECT_TRUE(watcher.expired()) << "bus still alive after the last owner released it";
}

// Releasing the last owner must close every descriptor the bus opened
// (CAN socket + wake eventfd)
TEST_F(RegistryTest, NoLeakedFileDescriptors) {
    const size_t before = open_fd_count();
    {
        auto bus = can_core::acquire(opts_for("vcan0"));
        ASSERT_NE(bus, nullptr);
        EXPECT_GT(open_fd_count(), before);   // socket + eventfd are open now
    }
    EXPECT_EQ(open_fd_count(), before);
}

// A failed acquire returns nullptr with a reason, and is not remembered:
// a later valid acquire still works
TEST_F(RegistryTest, FailureIsNotCached) {
    std::string err;
    auto bad = can_core::acquire(opts_for("nope0"), &err);
    EXPECT_EQ(bad, nullptr);
    EXPECT_FALSE(err.empty());

    err.clear();
    auto good = can_core::acquire(opts_for("vcan0"), &err);
    EXPECT_NE(good, nullptr) << err;
}

// After the bus has been fully released, a new acquire creates a fresh, working bus
TEST_F(RegistryTest, ReacquireAfterReleaseGivesWorkingBus) {
    std::weak_ptr<CanBus> first;
    {
        auto bus = can_core::acquire(opts_for("vcan0"));
        ASSERT_NE(bus, nullptr);
        first = bus;
    }
    ASSERT_TRUE(first.expired());

    std::string err;
    auto bus = can_core::acquire(opts_for("vcan0"), &err);
    ASSERT_NE(bus, nullptr) << err;

    can_frame f{};
    f.can_id = 0x123;
    f.len = 1;
    f.data[0] = 0xAB;
    EXPECT_EQ(bus->send(f), can_core::SendResults::success);
}

// A second caller asking for different thread options still gets the existing bus
// (first caller's options win; a warning is printed)
TEST_F(RegistryTest, DifferentOptionsStillShareBus) {
    auto a = can_core::acquire(opts_for("vcan0"));
    ASSERT_NE(a, nullptr);

    CanBusOptions other = opts_for("vcan0");
    other.rx_priority = a->options().rx_priority + 1;
    auto b = can_core::acquire(other);

    ASSERT_NE(b, nullptr);
    EXPECT_EQ(a.get(), b.get());
    EXPECT_EQ(b->options().rx_priority, a->options().rx_priority);   // first one kept
}

// Different interfaces get independent buses
TEST_F(RegistryTest, DifferentInterfacesGetDifferentBuses) {
    if (!iface_exists("vcan1")) GTEST_SKIP() << "vcan1 not available";
    auto a = can_core::acquire(opts_for("vcan0"));
    auto b = can_core::acquire(opts_for("vcan1"));
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    EXPECT_NE(a.get(), b.get());
}

// Many threads acquiring at the same moment must all end up with ONE bus.
// Run this under the ThreadSanitizer build too.
TEST_F(RegistryTest, ConcurrentAcquireGetsSameBus) {
    constexpr int kThreads = 8;
    std::vector<std::shared_ptr<CanBus>> got(kThreads);
    std::vector<std::thread> threads;
    for (int i = 0; i < kThreads; ++i)
        threads.emplace_back([&got, i] { got[i] = can_core::acquire(opts_for("vcan0")); });
    for (auto& t : threads) t.join();

    ASSERT_NE(got[0], nullptr);
    for (int i = 1; i < kThreads; ++i) EXPECT_EQ(got[i].get(), got[0].get());
}
