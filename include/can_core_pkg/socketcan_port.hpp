#pragma once
#include <can_core_pkg/types.hpp>
#include <string>
#include <sys/socket.h>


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
            SendResults send(const can_frame& frame) noexcept;
            RecvResults recv(RxFrame* out, int max, int timeout) noexcept;
            bool open(const std::string& ifname, std::string* error);

        private:
            static constexpr int kBatch = 32;
            static constexpr size_t kCtrlSize = CMSG_SPACE(sizeof(timespec)) + CMSG_SPACE(sizeof(uint32_t));
            uint32_t ovfl_now_ = 0;
            uint32_t last_ovfl_ = 0;
            int sock_fd = -1;
            int wake_fd = -1;
            mmsghdr msgs_[kBatch]{};
            iovec iov_[kBatch]{};
            can_frame frames_[kBatch]{};
            alignas(cmsghdr) unsigned char ctrl_[kBatch][kCtrlSize]{};





    };
} //namespace can_core
