#pragma once
#include <linux/can.h>
#include <types.hpp>

namespace can_core{
    class ICanPort{
        virtual ~ICanPort() = default;
        virtual SendResults send(const can_frame) noexcept = 0;
        virtual RecvResults recv(RxFrame* out, int max, int timeout) noexcept = 0;
        virtual void wake() noexcept = 0;
        virtual bool SetFilters(can_filter* filters, int count) = 0;
    };
}; // namespace can_core
