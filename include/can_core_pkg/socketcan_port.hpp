#include <string>
#include <stdint.h>


struct can_bus_options {
    std::string can_port = "can0";
    int rx_priority = 80;
    int rx_cpu = -1; // Do not change this or raspi will blow up
    int recv_batch = 32;
    uint32_t bitrate = 1000000;    // only used for the load estimate
};
