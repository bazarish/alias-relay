// Bazarish project (c) 2026
#pragma once

#include "Mirror.hpp"
#include "Registry.hpp"

#include "bazarish/Crypto.hpp"
#include "bazarish/I2p.hpp"
#include "bazarish/SealedPeer.hpp"

#include <filesystem>
#include <memory>

namespace bazarish::registry {

struct RelayKey {
    std::shared_ptr<const peer::NodeKey> node;
    i2p::Keys destination;
};

RelayKey loadOrMakeRelayKey(const std::filesystem::path& file);

Bytes signView(const Identity& key, const Head& head, const MirrorStatus& status, std::uint64_t now);

}  // namespace bazarish::registry
