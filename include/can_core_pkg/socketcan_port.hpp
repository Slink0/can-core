#pragma once
#include <can_core_pkg/types.hpp>
#include <string>

namespace can_core{
    class SocketCanPort{
        public:
            // Destructor
            ~SocketCanPort();

            // Default constructor
            SocketCanPort() = default;

            // Copy consturctor and assignment operator
            SocketCanPort(const SocketCanPort&) = delete;
            SocketCanPort& operator= (const SocketCanPort&) = delete;

            // Move semantics
            SocketCanPort(SocketCanPort&& other) = delete;
            SocketCanPort& operator= (SocketCanPort&&) = delete;

            // Core lifecycle
            void wake() noexcept;
            bool set_filters(const can_filter* filters, int count);
            SendResults send(const can_frame&) noexcept;
            RecvResults recv(RxFrame* out, int max, int timeout);
            bool open(const std::string& ifname, std::string* error);
        private:
            int sock_fd = -1;
            int wake_fd = -1;



    };
} //namespace can_core
