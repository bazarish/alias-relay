// Bazarish project (c) 2026
#include "RelayKey.hpp"
#include "bazarish/RegistryCodec.hpp"
#include "bazarish/RegistryTypes.hpp"

#include "bazarish/PrivateFile.hpp"
#include "bazarish/RegistryCbor.hpp"

#include <fstream>
#include <sstream>

namespace bazarish::registry {

Identity loadOrMakeRelayKey(const std::filesystem::path& file)
{
    if (!std::filesystem::exists(file)) {
        Identity made = Identity::generate();
        writePrivateFile(file, made.privatePem());
        return made;
    }
    std::ifstream in(file, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    if (!in.good() && !in.eof()) {
        throw std::runtime_error("cannot read the relay key " + file.string());
    }
    return Identity::fromPrivatePem(text.str());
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
