// Bazarish project (c) 2026
#pragma once

#include "Mirror.hpp"
#include "Registry.hpp"

#include "bazarish/Crypto.hpp"

#include <filesystem>

namespace bazarish::registry {

Identity loadOrMakeRelayKey(const std::filesystem::path& file);

Bytes signView(const Identity& key, const Head& head, const MirrorStatus& status, std::uint64_t now);

}  // namespace bazarish::registry
