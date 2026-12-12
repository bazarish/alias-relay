// Bazarish project (c) 2026
#include "RelayKey.hpp"
#include "bazarish/RegistryCodec.hpp"
#include "bazarish/RegistryTypes.hpp"

#include "bazarish/JsonRead.hpp"
#include "bazarish/PrivateFile.hpp"
#include "bazarish/RegistryCbor.hpp"

namespace bazarish::registry {

namespace {

constexpr char kNodeField[] = "node";
constexpr char kDestinationField[] = "i2p";

}  // namespace

RelayKey loadOrMakeRelayKey(const std::filesystem::path& file)
{
    if (!std::filesystem::exists(file)) {
        RelayKey made{std::make_shared<const peer::NodeKey>(peer::makeNodeKey()), i2p::Keys::generate()};
        const std::vector<std::uint8_t> encoded = nlohmann::json::to_cbor(
            {{kNodeField, peer::nodeKeyPem(*made.node)}, {kDestinationField, binary(made.destination.blob())}});
        writePrivateFile(file, std::string(encoded.begin(), encoded.end()));
        return made;
    }
    const Bytes bytes = readFileBytes(file);
    const nlohmann::json held = parseCbor(bytes);
    const auto& blob = held.at(kDestinationField).get_binary();
    return RelayKey{std::make_shared<const peer::NodeKey>(peer::nodeKeyFromPem(held.at(kNodeField).get<std::string>())),
        i2p::Keys::fromBlob(Bytes(blob.begin(), blob.end()))};
}

Bytes signView(const Identity& key, const Head& head, const MirrorStatus& status, const std::uint64_t now)
{
    nlohmann::json body = {{"v", kFormatVersion}, {"headSeq", head.seq}, {"headHash", binary(sha256(encodeHead(head)))},
        {"time", now}};
    if (status.stuckAtSeq.has_value()) {
        body["stuck"] = {{"headSeq", *status.stuckAtSeq}, {"reason", status.stuckReason}};
    }
    const Bytes bytes = canonicalCbor(body);
    return canonicalCbor({{"body", binary(bytes)}, {"key", ownerKeyJson(publicKeyOf(key))},
        {"sig", signatureJson(signBody(key, kViewDomain, bytes))}});
}

}  // namespace bazarish::registry
