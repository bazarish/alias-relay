// Bazarish project (c) 2026
#include "Anchors.hpp"

namespace bazarish::registry {

OwnerKey builtInRoot()
{
    return ownerKeyFromJson({{"c", nlohmann::json::binary(fromHex(kRootClassicalHex))},
        {"q", nlohmann::json::binary(fromHex(kRootPqHex))}});
}

}  // namespace bazarish::registry
