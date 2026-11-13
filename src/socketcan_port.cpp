#include <cerrno>
#include <string>
#include <cstring>        // std::strerror
#include <net/if.h>       // if_nametoindex
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>
#include <linux/can.h>
#include <sys/uio.h>
#include <linux/can/raw.h>
#include <algorithm>
#include <chrono>
#include <poll.h>
#include <can_core_pkg/socketcan_port.hpp>
#include <can_core_pkg/types.hpp>
#include <ctime>



namespace can_core{


    // TODO: I got lazy add this to header later
    namespace {
        using Status = RecvResults::Status;

        int64_t now_mono_ns() noexcept {
            timespec ts;
            ::clock_gettime(CLOCK_MONOTONIC, &ts);
            return int64_t(ts.tv_sec) * 1'000'000'000 + ts.tv_nsec;
        };
    }

    SocketCanPort::~SocketCanPort(){
        if (sock_fd >= -1) ::close(sock_fd);
        if (wake_fd >= -1) ::close(wake_fd);
    };

    void SocketCanPort::wake() noexcept{
        const uint64_t one = 1;
        ssize_t ret;

        do{
            ret = ::write(wake_fd, &one, sizeof(one));
        } while (ret < 0 && errno == EINTR);        // Retry if interrupted by a signal
        // If ret < 0 with EAGAIN, the counter is saturated: a wake is already pending,
        // so the RX thread will wake up anyway. Nothing else to do.
    };

    bool SocketCanPort::set_filters(const can_filter* filters, int count){
        return ::setsockopt(sock_fd, SOL_CAN_RAW, CAN_RAW_FILTER, filters, count * sizeof(can_filter)) == 0;
    };


    bool SocketCanPort::open(const std::string& ifname, std::string* error){

        auto fail = [&](const std::string& what){
            if(error) *error = what + ": " + std::strerror(errno);
                return false;
        };

        if(sock_fd >= 0){
            return fail("Can Socket already open");
        }

        // Implement SOCK_CLOEXEC for atomic execution of socket
        sock_fd = socket(PF_CAN, SOCK_RAW | SOCK_CLOEXEC, CAN_RAW);
        if(sock_fd < 0){
            return fail("CAN Socket failed to open");
        }

        const unsigned interface_number = ::if_nametoindex(ifname.c_str());

        // Check if the interface name actually exists
        if(interface_number == 0){
            return fail("No such CAN interface: " + ifname);
        }

        sockaddr_can addr{};
        addr.can_family = AF_CAN;
        addr.can_ifindex = static_cast<int>(interface_number);
        if(::bind(sock_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0){
            return fail("Failed to bind to: " + ifname);
        }

        const int on = 1;
        if(::setsockopt(sock_fd, SOL_SOCKET, SO_TIMESTAMPNS, &on, sizeof(on)) < 0){
            return fail("SO_TIMESTAMPNS");
        }
        if(::setsockopt(sock_fd, SOL_SOCKET, SO_RXQ_OVFL, &on, sizeof(on)) < 0){
            return fail("SO_RQX_OVDLW");
        }


        // Implement EFD_NONBLOCK for atomic execution of file descriptor
        wake_fd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        if(wake_fd < 0){
            return fail("File descriptor failed");
        }

        return true;

    };

    SendResults SocketCanPort::send(const can_frame& frame) noexcept{
        if(sock_fd < 0){
            return SendResults::network_down;
        }

        ssize_t network_status;


        do{
            network_status = ::send(sock_fd, &frame, sizeof(frame), MSG_DONTWAIT);
        } while (network_status < 0 && errno == EINTR);

        // Full size of from sent
        if (network_status == static_cast<size_t>(sizeof(frame))){
            return SendResults::success;
        };

        switch(network_status){
            case ENOBUFS:                       // TX queue is full
                return SendResults::queue_full;
            case ENETDOWN:                      // Network is down
            case ENODEV:                        // Network is removed
                return SendResults::network_down;
            default:
                return SendResults::error;      // Some other error occured
        }
    };

    RecvResults SocketCanPort::recv(RxFrame* out, int max, int timeout) noexcept{
        // wait for frames, wake, or timeout
        pollfd fds[2] = {{sock_fd, POLLIN, 0}, {wake_fd, POLLIN, 0}};
        const int poll_result = ::poll(fds, 2, timeout);
        if(poll_result == 0){
            return {0, RecvResults::Status::timeout};
        }
        if(poll_result < 0){
            return {0, errno == EINTR ? RecvResults::Status::timeout : RecvResults::Status::down};  // Check for blocking or timeout
        }

        // early exits from sending, writing takes priority, then socket errors
        if(fds[1].revents & POLLIN){
            uint64_t value = 0;
            ::read(wake_fd, &value, sizeof(value));
            return {0, RecvResults::Status::woken};
        }

        if(fds[0].revents & (POLLHUP | POLLNVAL | POLLERR)){
            return {0, RecvResults::Status::down};
        }

        // Read a batch
        const int num_max_frames = std::min(max, kBatch);
        for(int i = 0; i < num_max_frames; ++i){
            iov_[i] = {&frames_[i], sizeof(can_frame)};
            msgs_[i].msg_hdr = {};
            msgs_[i].msg_hdr.msg_iov = &iov_[i];
            msgs_[i].msg_hdr.msg_iovlen = 1;
            msgs_[i].msg_hdr.msg_control = ctrl_[i];
            msgs_[i].msg_hdr.msg_controllen = kCtrlSize;   // must be reset every call
        };

        const int num_frames = ::recvmmsg(sock_fd, msgs_, num_max_frames, MSG_DONTWAIT, nullptr);
        if(num_frames < 0){
            return {0, (errno == EAGAIN || errno == EINTR) ? RecvResults::Status::down : RecvResults::Status::timeout};
        };

        // convert: the frame, the kernel's timestamp, and our monotonic dequeue time
        const int64_t mono = now_mono_ns();
        int count = 0;
        for(int i = 0; i < num_frames; ++i){
            RxFrame& rx = out[count++];
            rx.frame = frames_[i];
            rx.mono_stamp_ns = mono;
            rx.kernel_time_stamp_ns = 0;
            for(cmsghdr* c = CMSG_FIRSTHDR(&msgs_[i].msg_hdr); c; c = CMSG_NXTHDR(&msgs_[i].msg_hdr, c)){
                if(c->cmsg_level != SOL_SOCKET) continue;
                if(c->cmsg_type == SCM_TIMESTAMPNS){
                    timespec ts;
                    std::memcpy(&ts, CMSG_DATA(c), sizeof(ts));
                    rx.kernel_time_stamp_ns = int64_t(ts.tv_sec) * 1'000'000'000 +ts.tv_nsec;
                }
                else if(c->cmsg_type == SO_RXQ_OVFL){
                    std::memcpy(&ovfl_now_, CMSG_DATA(c), sizeof(uint32_t));
                }
            }
        }

        // return frames dropped by the kernel
        RecvResults dropped{count, count ? RecvResults::Status::frames : RecvResults::Status::timeout};
        dropped.overflow_delta = ovfl_now_ - last_ovfl_;
        last_ovfl_ = ovfl_now_;
        return dropped;
    }

} //namespace can_core

// (╯°□°)╯︵ ┻━┻ (me when socket fails)
