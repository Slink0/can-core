#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <can_core_pkg/socketcan_port.hpp>
#include <can_core_pkg/types.hpp>

namespace can_core{
    using RxCallback = void (*)(void* context, const RxFrame& frame);

    struct CanBusOptions{
        std::string ifname = "vcan0";
        int rx_priority = 80;
        int rx_cpu = -1;            // Do not change this or else raspi will get cooked (not really)
    };

    class CanBus{
        public:

            //  CanBus constructor
            explicit CanBus(const CanBusOptions& opts) : opts_(opts){};

            // CanBus destructor
            ~CanBus() { stop(); };

            // CanBus copy constructor and assignment operators
            CanBus(const CanBus&) = delete;
            CanBus& operator=(const CanBus&) = delete;

            // Socket initialization
            bool start(std::string* error = nullptr);   // Open the socket and start the RX thread
            void stop();

            // Subscription services
            SubscriptionId subscribe(canid_t id, canid_t mask, RxCallback call_back, void* context);
            void unsubscribe(SubscriptionId sub);
            [[nodiscard]] SendResults send(const can_frame&) noexcept;

            // CAN socket statistics
            BusState state() const noexcept {return state_.load(std::memory_order_relaxed);};
            BusStats stats() const noexcept;
            CanBusOptions options() const noexcept;


        private:
            // Single subscription slot that maps incoming CAN message IDs to a user-defined callback function
            struct Slot{
                std::atomic<bool> active = false;
                canid_t id = 0, mask = 0;
                RxCallback call_back = nullptr;
                void* context = nullptr;
                uint16_t generation = 0;
            };

            void rx_loop();
            void handle(const RxFrame& rx);
            void handle_error(const can_frame& frame);
            void update_filters();

            CanBusOptions opts_;
            SocketCanPort port_;
            std::thread rx_thread_;
            std::atomic<bool> running_{false};
            std::atomic<uint64_t> rx_epoch_ = 0;

            std::mutex sub_mutex_;
            Slot slots_[nMaxSubscriptions];

            // CAN bus and receive/transmission stats
            std::atomic<BusState> state_{BusState::active};
            std::atomic<uint64_t> rx_frames_ = 0, tx_frames_ = 0, rx_dropped_, tx_dropped_ = 0, rx_overflows_ = 0, rx_unmatched_ = 0, error_frames_ = 0, bus_off_count_ = 0;
    };
}   // namespace can_core
