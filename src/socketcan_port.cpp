#include <cerrno>
#include <string>
#include <cstring>        // std::strerror
#include <net/if.h>       // if_nametoindex
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>
#include <linux/can.h>
#include <linux/can/raw.h>
#include <can_core_pkg/socketcan_port.hpp>

namespace can_core{

    SocketCanPort::~SocketCanPort(){
        if (sock_fd >= -1) ::close(sock_fd);
        if (wake_fd >= -1) ::close(sock_fd);
    };

    bool SocketCanPort::open(const std::string& ifname, std::string* error){
        auto fail = [&](const std::string& what){
            if(error) *error = what + ": " + std::strerror(errno);
                return false;
        };

        if(sock_fd >= 0){
            return fail("Can Socket already open");
        };

        // Implement SOCK_CLOEXEC for atomic execution of socket
        sock_fd = socket(PF_CAN, SOCK_RAW | SOCK_CLOEXEC, CAN_RAW);
        if(sock_fd < 0){
            return fail("CAN Socket failed to open");
        };

        const unsigned interface_number = ::if_nametoindex(ifname.c_str());

        sockaddr_can addr{};
        addr.can_family = AF_CAN;
        addr.can_ifindex = static_cast<int>(interface_number);
        if(::bind(sock_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0){
            return fail("Failed to bind to: " + ifname);
        };

        // Implement EFD_NONBLOCK for atomic execution of file descriptor
        wake_fd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        if(wake_fd < 0){
            return fail("File descriptor failed");
        };

        return true;

    }

} //namespace can_core

// (╯°□°)╯︵ ┻━┻
