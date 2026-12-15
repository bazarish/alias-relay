// Bazarish project (c) 2026
#include "RelayKey.hpp"
#include "bazarish/SecretBytes.hpp"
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
        const SecretBytes pem = peer::nodeKeyPem(*made.node);
        const SecretJson document(nlohmann::json{{kNodeField, std::string(pem.bytes().begin(), pem.bytes().end())},
            {kDestinationField, binary(made.destination.blob())}});
        writePrivateFile(file, SecretBytes(nlohmann::json::to_cbor(document.value)));
        return made;
    }
    const SecretBytes stored(readFileBytes(file));
    const SecretJson held(parseCbor(stored.bytes()));
    const auto& blob = held.value.at(kDestinationField).get_binary();
    const std::string& pem = held.value.at(kNodeField).get_ref<const std::string&>();
    return RelayKey{std::make_shared<const peer::NodeKey>(peer::nodeKeyFromPem(SecretBytes(Bytes(pem.begin(), pem.end())))),
        i2p::Keys::fromBlob(Bytes(blob.begin(), blob.end()))};
}

Bytes signView(const Identity& key, const Head& head, const MirrorStatus& status, const std::uint64_t now)
{
    nlohmann::json body = {{"v", kFormatVersion}, {"headSeq", head.seq}, {"headHash", binary(keyDigest(encodeHead(head)))},
        {"time", now}};
    if (status.stuckAtSeq.has_value()) {
        body["stuck"] = {{"headSeq", *status.stuckAtSeq}, {"reason", status.stuckReason}};
    }
    const Bytes bytes = canonicalCbor(body);
    return canonicalCbor({{"body", binary(bytes)}, {"key", ownerKeyJson(publicKeyOf(key))},
        {"sig", signatureJson(signBody(key, kViewDomain, bytes))}});
}

}  // namespace bazarish::registry
