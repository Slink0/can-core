#pragma once
#include <linux/can.h>
#include <cstdint>

namespace can_core{
    inline constexpr int kRecvBatch = 32;

    struct RxFrame{
        can_frame frame;                    //Classic CAN frame structure
        int64_t kernel_time_stamp_ns = 0;   //CLOCK_REALTIME: Real time clock
        int64_t mono_stamp_ns = 0;          //CLOCK_MONOTONIC: Elapsed time clock
    };


    enum class BusState : uint8_t{
        active,                         //Error counters < 96: normal operation
        warning,                        //An error counter >= 96: there is going to be an issue
        passive,                        //An error counter >= 128: there is an issue, frame delay
        bus_off                         //TX counter >= 256: controller stopped until restarted
    };

    enum class SendResults : uint8_t{
        success,                        //NOT A SOFTWARE PROBLEM: Kernel accepted the frame
        queue_full,                     //ENOBUFS: TX queue is full
        network_down,                   //ENETDOWN/ENODEV: interface is down or device is removed
        error                           //something stupid happened: logs anyother errno
    };

    struct RecvResults{
        int count = 0;
        enum class Status : uint8_t { frames, timeout, woken, down};
        Status status = Status::timeout;
        uint32_t overflow_delta = 0;

    };

    struct BusStats{
        uint64_t rx_frame = 0;
        uint64_t tx_frame = 0;
        uint64_t rx_dropped = 0;
        uint64_t tx_dropped = 0;        //send() return queue full
        uint64_t rx_overflow = 0;       //kernel socket-buffer drops (SO_RXQ_OVFL)
        uint64_t rx_unmatched = 0;      // received but no subscriber matched
        uint64_t error_frames = 0;
        uint64_t bus_off_count = 0;
        double load = 0.0;
        BusState state = BusState::active;

    };

    struct SubscriptionId{
        int16_t slot = -1;
        uint16_t generation = 0;
        bool valid() const{ return slot >= 0; }
    };

    inline constexpr int nMaxSubscriptions = 16;
};
