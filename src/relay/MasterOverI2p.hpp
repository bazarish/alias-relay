// Bazarish project (c) 2026
#pragma once

#include "Mirror.hpp"

#include "bazarish/I2p.hpp"

#include <memory>
#include <string>

namespace bazarish::registry {

MasterFetch masterOverI2p(std::shared_ptr<i2p::Endpoint> endpoint, std::string address);

}  // namespace bazarish::registry
