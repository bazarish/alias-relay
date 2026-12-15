// Bazarish project (c) 2026
#pragma once

#include "Mirror.hpp"

#include "bazarish/I2p.hpp"
#include "bazarish/SealedPeer.hpp"

#include <memory>
#include <string>

namespace bazarish::registry {

MasterFetch masterOverI2p(std::shared_ptr<i2p::Endpoint> endpoint, std::string address);
// For a node given as <host>#<fingerprint>: the request travels sealed to the node's card.
MasterFetch nodeOverI2p(std::shared_ptr<i2p::Endpoint> endpoint, std::shared_ptr<peer::Client> peers, std::string address);

}  // namespace bazarish::registry
