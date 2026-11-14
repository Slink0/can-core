#include <chrono>
#include <linux/can/error.h>
#include <can_core_pkg/can_bus.hpp>
#include <can_core_pkg/rt_utils.hpp>

namespace can_core{
    bool CanBus::start(std::string* error){
        // Check if CanBus is already running
        if (running_.load(std::memory_order_acquire)){
            return true;
        }
        // Open the socket
        if(!port_.open(opts_.ifname, error)){
            return false;
        }
        {
            std::lock_guard<std::mutex> lock(sub_mutex_);
            update_filters();   // no subscription yet so nothing is received, add filters before anything is received
        }

        // Set the running status to true then run the thread
        running_.store(true, std::memory_order_release);
        rx_thread_ = std::thread(&CanBus::rx_loop, this);

        return true;
    }

    void CanBus::stop(){
        // Set running flag to false and ping the file descriptor for the updated state
        running_.store(false, std::memory_order_release);
        port_.wake();
        if(rx_thread_.joinable()){
            rx_thread_.join();
        };
    }

    void CanBus::rx_loop(){

        make_realtime(opts_.rx_priority, opts_.rx_cpu);
        prefault_stack();

        RxFrame batch[kRecvBatch];

        while (running_.load(std::memory_order_acquire)){
            const RecvResults results = port_.recv(batch, kRecvBatch, 100);

            if(results.overflow_delta){
                rx_overflows_.fetch_add(results.overflow_delta);
            }

            if(results.status == RecvResults::Status::frames){
                for (int i = 0; i < results.count; ++i){
                    handle(batch[i]);
                }
            }
            else if(results.status == RecvResults::Status::down){
                state_.store(BusState::bus_off, std::memory_order_relaxed);
                running_.store(false, std::memory_order_release);
                break;
            }
            rx_epoch_.fetch_add(1, std::memory_order_release);
        }

    }

    void CanBus::handle(const RxFrame &rx){
        const canid_t raw = rx.frame.can_id;
        if(raw & CAN_ERR_FLAG){
            handle_error(rx.frame);
            return;
        }
        if(raw & (CAN_EFF_FLAG | CAN_RTR_FLAG)){
            return;
        }

        const canid_t id = raw & CAN_SFF_MASK;
        bool matched = false;
        for (Slot& slot : slots_){
            if(!slot.active.load(std::memory_order_acquire)) continue;
            if((id & slot.mask) == (slot.id & slot.mask)){
                slot.call_back(slot.context, rx);
                matched = true;
            }

            rx_frames_.fetch_add(1, std::memory_order_relaxed);
            if(!matched){
                rx_unmatched_.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }

    void CanBus::handle_error(const can_frame& frame){
        error_frames_.fetch_add(1, std::memory_order_relaxed);
        if(frame.can_id & CAN_ERR_BUSOFF){
            state_.store(BusState::bus_off, std::memory_order_relaxed);
            bus_off_count_.fetch_add(1, std::memory_order_relaxed);
        }
        else if (frame.can_id & CAN_ERR_RESTARTED){
            state_.store(BusState::active, std::memory_order_relaxed);
        }
        else if(frame.can_id & CAN_ERR_CRTL){
            const uint8_t condition_flag = frame.data[1];
            if (condition_flag & (CAN_ERR_CRTL_RX_PASSIVE | CAN_ERR_CRTL_TX_PASSIVE)) {
                state_.store(BusState::passive, std::memory_order_relaxed);
            }
            else if(condition_flag & (CAN_ERR_CRTL_RX_WARNING | CAN_ERR_CRTL_TX_WARNING)){
                state_.store(BusState::warning, std::memory_order_relaxed);

            }
            #ifdef CAN_ERR_CRTL_ACTIVE
                else if (condition_flag & CAN_ERR_CRTL_ACTIVE)
                    state_.store(BusState::active, std::memory_order_relaxed);
            #endif
        }
    }

    SubscriptionId CanBus::subscribe(canid_t id, canid_t mask, RxCallback call_back, void* context){
        std::lock_guard<std::mutex> lock(sub_mutex_);
        for (int i = 0; i < nMaxSubscriptions; i++){
            Slot& slot = slots_[i];
            if (!slot.active.load(std::memory_order_relaxed)){
                slot.id = id;
                slot.mask = mask;
                slot.call_back = call_back;
                slot.context = context;
                ++slot.generation;
                slot.active.store(true, std::memory_order_release);
                update_filters();
                return {static_cast<int16_t>(i), slot.generation};
            }
        }
        return{};
    }

    void CanBus::unsubscribe(SubscriptionId sub){
        if(!sub.valid() || sub.slot >= nMaxSubscriptions) return;
        if (std::this_thread::get_id() == rx_thread_.get_id()) return;

        std::lock_guard<std::mutex> lock(sub_mutex_);
        Slot& slot = slots_[sub.slot];
        if(slot.generation != sub.generation || !slot.active.load(std::memory_order_relaxed)) return;
        slot.active.store(false, std::memory_order_release);
        update_filters();

        const uint64_t snapshot_val = rx_epoch_.load(std::memory_order_acquire);
        port_.wake();
        while (running_.load(std::memory_order_acquire) && rx_epoch_.load(std::memory_order_acquire) < snapshot_val + 2){
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    void CanBus::update_filters() {
        std::fprintf(stderr, "update_filters called\n");
        constexpr canid_t kStdOnly = CAN_EFF_FLAG | CAN_RTR_FLAG;
        can_filter filters[nMaxSubscriptions];
        int n = 0;
        for (Slot& slot : slots_)
            if (slot.active.load(std::memory_order_relaxed))
                filters[n++] = {slot.id, slot.mask | kStdOnly};
        port_.set_filters(n ? filters : nullptr, n);
    }

    SendResults CanBus::send(const can_frame& frame) noexcept {
        const SendResults result = port_.send(frame);
        if (result == SendResults::success)           tx_frames_.fetch_add(1, std::memory_order_relaxed);
        else if (result == SendResults::queue_full)   tx_dropped_.fetch_add(1, std::memory_order_relaxed);
        else if (result == SendResults::network_down) state_.store(BusState::bus_off, std::memory_order_relaxed);
        return result;
    }

    BusStats CanBus::stats() const noexcept {
        BusStats stats;
        stats.rx_frame = rx_frames_.load(std::memory_order_relaxed);
        stats.tx_frame = tx_frames_.load(std::memory_order_relaxed);
        stats.rx_dropped = rx_dropped_.load(std::memory_order_relaxed);
        stats.tx_dropped = tx_dropped_.load(std::memory_order_relaxed);
        stats.rx_overflow = rx_overflows_.load(std::memory_order_relaxed);
        stats.rx_unmatched = rx_unmatched_.load(std::memory_order_relaxed);
        stats.error_frames = error_frames_.load(std::memory_order_relaxed);
        stats.bus_off_count = bus_off_count_.load(std::memory_order_relaxed);
        stats.state = state();
        return stats;
    }

    CanBusOptions CanBus::options() const noexcept{
        return opts_;
    }

}  // namespace can_core
