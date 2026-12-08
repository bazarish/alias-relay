// Bazarish project (c) 2026
#pragma once

#include "Registry.hpp"

#include "bazarish/BlindRsa.hpp"
#include "bazarish/Crypto.hpp"
#include "bazarish/RegistryBox.hpp"
#include "bazarish/RegistryKeys.hpp"

#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <vector>

namespace registrykit {

using namespace bazarish;
using namespace bazarish::registry;

inline constexpr std::uint64_t kStart = 1'800'000'000;
inline constexpr std::size_t kReceiptBytes = 32;

class Publisher {
public:
    Publisher() : Publisher(Identity::generate()) {}

    explicit Publisher(Identity rootKey)
        : root(std::move(rootKey)), headKey(Identity::generate()), channel(Key::generateSealing())
    {
        cert = certify(headKey, 0, std::numeric_limits<std::uint64_t>::max());
    }

    RootSigned certify(const Identity& key, const std::uint64_t notBefore, const std::uint64_t notAfter) const
    {
        const Bytes body = encodeHeadCert(HeadCert{publicKeyOf(key), channel.publicDer(), notBefore, notAfter});
        return RootSigned{body, signBody(root, kHeadKeyDomain, body)};
    }

    RootSigned rootDoc(const char* const domain, const Bytes& body) const
    {
        return RootSigned{body, signBody(root, domain, body)};
    }

    SignedHead sign(const Head& head) const
    {
        const Bytes bytes = encodeHead(head);
        return SignedHead{bytes, signBody(headKey, kHeadDomain, bytes), cert};
    }

    SignedHead step(Registry& registry, const std::uint64_t now, const std::function<void(Transition&)>& fill)
    {
        const Head base = registry.head();
        const std::unique_ptr<Transition> transition = registry.begin(now, base.seq + 1);
        fill(*transition);
        const std::vector<TokenCount> counts = tokens.empty() ? base.tokens : tokens;
        const SignedHead head = sign(transition->draft(epoch, now, counts));
        transition->commit(head);
        return head;
    }

    Identity root;
    Identity headKey;
    Key channel = Key::generateSealing();
    RootSigned cert;
    std::uint64_t epoch = 0;
    std::vector<TokenCount> tokens;
};

inline Bytes receipt()
{
    return randomBytes(kReceiptBytes);
}

struct Holder {
    SecretBytes nameSeed{randomBytes(kNameSeedBytes)};

    Identity owner(const SlotRef& slot, const std::uint32_t n = 0) const
    {
        return ownerIdentity(nameSeed, slot, n);
    }
};

inline Record makeRecord(const NameSlot& name, const Identity& owner, const std::uint64_t seq,
    const std::optional<std::string>& descriptor)
{
    const SealedBox box = sealRecord(name.bindingKey, name.slot, seq, keyIdOf(publicKeyOf(owner)), descriptor);
    return Record{seq, box, signBody(owner, kRecordDomain, recordSigned(name.slot, seq, box))};
}

inline Offer makeOffer(const SlotRef& slot, const Identity& from, const std::uint64_t termIndex,
    const OwnerKey& to, const std::uint64_t expiresAt)
{
    const Bytes body = encodeOfferBody(OfferBody{slot, termIndex, keyIdOf(publicKeyOf(from)), to, expiresAt});
    return Offer{body, signBody(from, kOfferDomain, body)};
}

inline Cell makeCell(const CellKeys& keys, const std::uint64_t seq, const std::uint64_t writtenAt, const Bytes& content)
{
    const SealedBox box = sealCell(keys.sealSeed, keys.cellId, seq, content);
    return Cell{publicKeyOf(keys.signer), seq, writtenAt, box,
        signBody(keys.signer, kCellDomain, cellSigned(keys.cellId, seq, box))};
}

}  // namespace registrykit
