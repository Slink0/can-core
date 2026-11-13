#pragma once
#include <memory>
#include <string>
#include <can_core_pkg/can_bus.hpp>

// Returns the shared, already-started bus for opts.ifname, creating it on first use.
namespace can_core{
    std::shared_ptr<CanBus> acquire(const CanBusOptions& opts, std::string* error = nullptr);
}   // namespace can_core
