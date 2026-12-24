// Bazarish project (c) 2026
#include "RegistryKit.hpp"
#include "TestUtil.hpp"

#include <limits>

using namespace registrykit;

namespace {

constexpr std::uint64_t kHour = 60 * 60;
constexpr std::uint64_t kCellContentByte = 0x5a;

struct Pair {
    testutil::ScratchDir dir{"registry"};
    Publisher master;
    Registry published{dir.path() / "master.db", publicKeyOf(master.root)};
    Registry mirror{dir.path() / "relay.db", publicKeyOf(master.root)};

    void sync(const std::uint64_t now)
    {
        const std::optional<Update> update = published.updateSince(mirror.head().seq);
        CHECK(update.has_value());
        mirror.apply(*update, now);
        CHECK(mirror.head() == published.head());
    }
};

Grant grantOf(const NameSlot& name, const Identity& owner, const std::uint64_t years, const std::uint64_t at)
{
    return Grant{name.slot, publicKeyOf(owner), priceOf(kFirstPrices, name.slot.length), at + years * kYearSeconds,
        receipt()};
}

bool sameState(Registry& a, Registry& b)
{
    return a.head() == b.head() && a.slotCount() == b.slotCount() && a.cellCount() == b.cellCount();
}

void checkGrantAndMirror()
{
    Pair pair;
    const Holder alice;
    const NameSlot name = deriveSlot(AliasQuery{"alice"});
    const Identity owner = alice.owner(name.slot);
    std::uint64_t now = kStart;
    pair.master.step(pair.published, now, [&](Transition& t) {
        t.addEntry(Entry{now, grantOf(name, owner, 1, now)});
    });
    pair.sync(now);

    const Head head = pair.mirror.head();
    const std::optional<Bytes> leaf = pair.mirror.leafBytes(name.slot);
    CHECK(leaf.has_value());
    CHECK(sparseRootOf(slotKey(name.slot), sparseLeafHash(slotKey(name.slot), *leaf), pair.mirror.slotProof(name.slot))
        == head.stateRoot);
    CHECK(decodeLeaf(*leaf).term->owner == publicKeyOf(owner));

    const NameSlot absent = deriveSlot(AliasQuery{"nobody"});
    CHECK(sparseRootOf(slotKey(absent.slot), std::nullopt, pair.mirror.slotProof(absent.slot)) == head.stateRoot);

    now += kHour;
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        t.addEntry(Entry{now, grantOf(name, Holder().owner(name.slot), 1, now)});
    }));
    CHECK(pair.published.head() == head);

    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        Grant cheap = grantOf(deriveSlot(AliasQuery{"bob"}), owner, 1, now);
        cheap.priceUsd -= 1;
        t.addEntry(Entry{now, cheap});
    }));
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        t.addEntry(Entry{now, grantOf(deriveSlot(AliasQuery{"bob"}), owner, kMaxPrepaidYears + 1, now)});
    }));
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        Grant odd = grantOf(deriveSlot(AliasQuery{"bob"}), owner, 1, now);
        odd.expiresAt += kHour;
        t.addEntry(Entry{now, odd});
    }));
    CHECK(pair.published.head() == head);
    CHECK(sameState(pair.published, pair.mirror));

    const NameSlot bob = deriveSlot(AliasQuery{"bob"});
    const NameSlot squatted{SlotRef{static_cast<std::uint8_t>(kAliasMaxLength), bob.slot.id}, SecretBytes()};
    const Identity squatter = Holder().owner(squatted.slot);
    const Identity bobOwner = alice.owner(bob.slot);
    pair.master.step(pair.published, now, [&](Transition& t) {
        t.addEntry(Entry{now, grantOf(squatted, squatter, 1, now)});
        t.addEntry(Entry{now, grantOf(bob, bobOwner, 1, now)});
    });
    pair.sync(now);
    CHECK(decodeLeaf(*pair.mirror.leafBytes(bob.slot)).term->owner == publicKeyOf(bobOwner));
    CHECK(decodeLeaf(*pair.mirror.leafBytes(squatted.slot)).term->owner == publicKeyOf(squatter));
    CHECK(decodeLeaf(*pair.mirror.leafBytes(bob.slot)).term->priceUsd == priceOf(kFirstPrices, bob.slot.length));
}

void checkRecordsAndLifecycle()
{
    Pair pair;
    const Holder alice;
    const NameSlot name = deriveSlot(AliasQuery{"alice"});
    const Identity owner = alice.owner(name.slot);
    std::uint64_t now = kStart;
    pair.master.step(pair.published, now, [&](Transition& t) {
        t.addEntry(Entry{now, grantOf(name, owner, 1, now)});
    });

    now += kHour;
    pair.master.step(pair.published, now, [&](Transition& t) {
        Leaf leaf = *t.leaf(name.slot);
        leaf.record = makeRecord(name, owner, 1, std::string("descriptor-1"));
        leaf.lastSeq = 1;
        t.putLeaf(leaf);
    });
    pair.sync(now);
    const Leaf stored = decodeLeaf(*pair.mirror.leafBytes(name.slot));
    CHECK(openRecord(name.bindingKey, name.slot, 1, keyIdOf(publicKeyOf(owner)),
              stored.record->box)->descriptor == "descriptor-1");

    now += kHour;
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        Leaf leaf = *t.leaf(name.slot);
        leaf.record = makeRecord(name, owner, 1, std::string("again"));
        t.putLeaf(leaf);
    }));
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        Leaf leaf = *t.leaf(name.slot);
        leaf.record = makeRecord(name, Holder().owner(name.slot), 2, std::string("stranger"));
        leaf.lastSeq = 2;
        t.putLeaf(leaf);
    }));
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        Leaf leaf = *t.leaf(name.slot);
        leaf.record.reset();
        t.putLeaf(leaf);
    }));

    const std::uint64_t expiry = decodeLeaf(*pair.published.leafBytes(name.slot)).term->expiresAt;
    now = expiry + kHour;
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        Leaf leaf = *t.leaf(name.slot);
        leaf.record = makeRecord(name, owner, 2, std::string("frozen"));
        leaf.lastSeq = 2;
        t.putLeaf(leaf);
    }));
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        t.addEntry(Entry{now, grantOf(name, Holder().owner(name.slot), 1, now)});
    }));
    pair.master.step(pair.published, now, [&](Transition& t) {
        t.addEntry(Entry{now, Renew{name.slot, expiry + kYearSeconds, receipt()}});
    });
    pair.sync(now);

    now = expiry + kYearSeconds + kFreezeSeconds + kHour;
    const Holder bob;
    const Identity next = bob.owner(name.slot);
    pair.master.step(pair.published, now, [&](Transition& t) {
        t.addEntry(Entry{now, grantOf(name, next, 1, now)});
    });
    now += kHour;
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        Leaf leaf = *t.leaf(name.slot);
        leaf.record = makeRecord(name, next, 1, std::string("restart"));
        leaf.lastSeq = 1;
        t.putLeaf(leaf);
    }));
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        Leaf leaf = *t.leaf(name.slot);
        leaf.record = makeRecord(name, next, std::numeric_limits<std::uint64_t>::max(), std::string("burnt"));
        leaf.lastSeq = std::numeric_limits<std::uint64_t>::max();
        t.putLeaf(leaf);
    }));
    pair.master.step(pair.published, now, [&](Transition& t) {
        Leaf leaf = *t.leaf(name.slot);
        CHECK(!leaf.record.has_value());
        CHECK(leaf.lastSeq == 1);
        leaf.record = makeRecord(name, next, 2, std::string("bob"));
        leaf.lastSeq = 2;
        t.putLeaf(leaf);
    });
    pair.sync(now);
    CHECK(sameState(pair.published, pair.mirror));
}

void checkTransfer()
{
    Pair pair;
    const NameSlot name = deriveSlot(AliasQuery{"carol"});
    const Identity seller = Holder().owner(name.slot);
    const Identity buyer = Holder().owner(name.slot);
    std::uint64_t now = kStart;
    pair.master.step(pair.published, now, [&](Transition& t) {
        t.addEntry(Entry{now, grantOf(name, seller, 2, now)});
    });
    const std::uint64_t termIndex = decodeLeaf(*pair.published.leafBytes(name.slot)).term->logIndex;

    now += kHour;
    const Offer withdrawn = makeOffer(name.slot, seller, termIndex, publicKeyOf(buyer), now + kOfferMaxSeconds);
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        Leaf leaf = *t.leaf(name.slot);
        leaf.offer = makeOffer(name.slot, seller, termIndex, publicKeyOf(buyer), now + kOfferMaxSeconds, 2);
        leaf.offerSeq = 2;
        t.putLeaf(leaf);
    }));
    pair.master.step(pair.published, now, [&](Transition& t) {
        Leaf leaf = *t.leaf(name.slot);
        leaf.offer = withdrawn;
        leaf.offerSeq = 1;
        t.putLeaf(leaf);
    });
    pair.sync(now);
    now += kHour;
    pair.master.step(pair.published, now, [&](Transition& t) {
        Leaf leaf = *t.leaf(name.slot);
        leaf.offer.reset();
        leaf.offerSeq = 2;
        t.putLeaf(leaf);
    });
    pair.sync(now);
    now += kHour;
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        t.addEntry(Entry{now, Transfer{name.slot, withdrawn, signBody(buyer, kAcceptDomain, withdrawn.body),
            priceOf(kFirstPrices, name.slot.length)}});
    }));
    now += kHour;
    const Offer offer = makeOffer(name.slot, seller, termIndex, publicKeyOf(buyer), now + kOfferMaxSeconds, 3);
    pair.master.step(pair.published, now, [&](Transition& t) {
        Leaf leaf = *t.leaf(name.slot);
        leaf.offer = offer;
        leaf.offerSeq = 3;
        t.putLeaf(leaf);
    });
    pair.sync(now);

    now += kHour;
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        t.addEntry(Entry{now, Transfer{name.slot, offer, signBody(seller, kAcceptDomain, offer.body),
            priceOf(kFirstPrices, name.slot.length)}});
    }));
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        const Offer forged = makeOffer(name.slot, buyer, termIndex, publicKeyOf(buyer), now + kHour);
        t.addEntry(Entry{now, Transfer{name.slot, forged, signBody(buyer, kAcceptDomain, forged.body),
            priceOf(kFirstPrices, name.slot.length)}});
    }));
    pair.master.step(pair.published, now, [&](Transition& t) {
        t.addEntry(Entry{now, Transfer{name.slot, offer, signBody(buyer, kAcceptDomain, offer.body),
            priceOf(kFirstPrices, name.slot.length)}});
    });
    pair.sync(now);
    const Leaf moved = decodeLeaf(*pair.mirror.leafBytes(name.slot));
    CHECK(moved.term->owner == publicKeyOf(buyer));
    CHECK(!moved.offer.has_value());
    CHECK(moved.offerSeq == 4);

    now += kHour;
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        t.addEntry(Entry{now, Transfer{name.slot, offer, signBody(buyer, kAcceptDomain, offer.body),
            priceOf(kFirstPrices, name.slot.length)}});
    }));
    CHECK(sameState(pair.published, pair.mirror));
}

void checkCatchUp()
{
    Pair pair;
    const NameSlot name = deriveSlot(AliasQuery{"dave"});
    const Identity owner = Holder().owner(name.slot);
    const Identity buyer = Holder().owner(name.slot);
    std::uint64_t now = kStart;
    pair.master.step(pair.published, now, [&](Transition& t) {
        t.addEntry(Entry{now, grantOf(name, owner, 1, now)});
    });
    const std::uint64_t termIndex = decodeLeaf(*pair.published.leafBytes(name.slot)).term->logIndex;
    for (std::uint64_t seq = 1; seq <= 2; ++seq) {
        now += kHour;
        pair.master.step(pair.published, now, [&](Transition& t) {
            Leaf leaf = *t.leaf(name.slot);
            leaf.record = makeRecord(name, owner, seq, std::string("descriptor"));
            leaf.lastSeq = seq;
            t.putLeaf(leaf);
        });
    }
    now += kHour;
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        Leaf leaf = *t.leaf(name.slot);
        leaf.record = makeRecord(name, owner, 4, std::string("skipped"));
        leaf.lastSeq = 4;
        t.putLeaf(leaf);
    }));
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        Leaf leaf = *t.leaf(name.slot);
        leaf.offerSeq = 1;
        t.putLeaf(leaf);
    }));
    pair.master.step(pair.published, now, [&](Transition& t) {
        Leaf leaf = *t.leaf(name.slot);
        leaf.offer = makeOffer(name.slot, owner, termIndex, publicKeyOf(buyer), now + kOfferMaxSeconds);
        leaf.offerSeq = 1;
        t.putLeaf(leaf);
    });
    now += kHour;
    pair.master.step(pair.published, now, [&](Transition& t) {
        Leaf leaf = *t.leaf(name.slot);
        leaf.offer.reset();
        leaf.offerSeq = 2;
        t.putLeaf(leaf);
    });

    pair.sync(now);
    CHECK(sameState(pair.published, pair.mirror));
    const Leaf caught = decodeLeaf(*pair.mirror.leafBytes(name.slot));
    CHECK(caught.lastSeq == 2);
    CHECK(caught.offerSeq == 2);
    CHECK(!caught.offer.has_value());
}

void checkCells()
{
    Pair pair;
    const Holder alice;
    const CellKeys keys = cellKeys(alice.nameSeed);
    const Bytes content(1, kCellContentByte);
    std::uint64_t now = kStart;
    pair.master.step(pair.published, now, [&](Transition& t) { t.putCell(makeCell(keys, 1, now, content)); });
    now += kHour;
    pair.master.step(pair.published, now, [&](Transition& t) { t.putCell(makeCell(keys, 2, now, content)); });
    pair.sync(now);
    const Cell stored = decodeCell(*pair.mirror.cellBytes(keys.cellId));
    CHECK(openCell(keys.sealSeed, keys.cellId, 2, stored.box)->bytes() == content);

    now += kHour;
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) { t.putCell(makeCell(keys, 2, now, content)); }));
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        Cell squatter = makeCell(cellKeys(Holder().nameSeed), 3, now, content);
        squatter.key = publicKeyOf(keys.signer);
        t.putCell(squatter);
    }));

    const Holder idle;
    const CellKeys idleKeys = cellKeys(idle.nameSeed);
    pair.master.step(pair.published, now, [&](Transition& t) { t.putCell(makeCell(idleKeys, 1, now, content)); });
    pair.sync(now);
    CHECK(pair.mirror.cellCount() == 2);

    now += kCellIdleSeconds - kHour;
    pair.master.step(pair.published, now, [&](Transition& t) { t.putCell(makeCell(keys, 3, now, content)); });
    pair.sync(now);
    CHECK(pair.mirror.cellCount() == 2);
    now += 2 * kHour;
    pair.master.step(pair.published, now, [&](Transition& t) { t.putCell(makeCell(keys, 4, now, content)); });
    pair.sync(now);
    CHECK(pair.mirror.cellCount() == 1);
    CHECK(!pair.mirror.cellBytes(idleKeys.cellId).has_value());
    CHECK(sparseRootOf(idleKeys.cellId, std::nullopt, pair.mirror.cellProof(idleKeys.cellId))
        == pair.mirror.head().cellRoot);
}

void checkMirrorRefusals()
{
    Pair pair;
    const NameSlot name = deriveSlot(AliasQuery{"dave"});
    const Identity owner = Holder().owner(name.slot);
    std::uint64_t now = kStart;
    pair.master.step(pair.published, now, [&](Transition& t) { t.addEntry(Entry{now, grantOf(name, owner, 1, now)}); });
    pair.sync(now);
    now += kHour;
    pair.master.step(pair.published, now, [&](Transition& t) {
        Leaf leaf = *t.leaf(name.slot);
        leaf.record = makeRecord(name, owner, 1, std::string("x"));
        leaf.lastSeq = 1;
        t.putLeaf(leaf);
        t.addEntry(Entry{now, grantOf(deriveSlot(AliasQuery{"erin"}), owner, 1, now)});
    });
    const Head before = pair.mirror.head();
    const Update honest = *pair.published.updateSince(before.seq);

    const auto refused = [&](const Update& update, const std::uint64_t clock) {
        bool thrown = false;
        try {
            pair.mirror.apply(update, clock);
        } catch (const std::exception&) {
            thrown = true;
        }
        CHECK(thrown);
        CHECK(pair.mirror.head() == before);
    };

    Update dropped = honest;
    dropped.entries.clear();
    refused(dropped, now);

    Update hidden = honest;
    hidden.leaves.clear();
    refused(hidden, now);

    Update tampered = honest;
    tampered.head.sig.pq[0] ^= 1;
    refused(tampered, now);

    refused(honest, now - 2 * kClockSkewSeconds - kHour);

    Update lying = honest;
    Leaf leaf = decodeLeaf(lying.leaves.front());
    leaf.lastSeq += 1;
    lying.leaves.front() = encodeLeaf(leaf);
    refused(lying, now);

    Publisher stranger;
    Update foreign = honest;
    foreign.head = stranger.sign(decodeHead(honest.head.head));
    refused(foreign, now);

    pair.mirror.apply(honest, now);
    CHECK(sameState(pair.published, pair.mirror));
    CHECK_THROWS(pair.mirror.apply(honest, now));
}

void checkEpochAndTime()
{
    Pair pair;
    std::uint64_t now = kStart;
    const NameSlot name = deriveSlot(AliasQuery{"frank"});
    const Identity owner = Holder().owner(name.slot);
    pair.master.epoch = 2;
    pair.master.step(pair.published, now, [&](Transition& t) { t.addEntry(Entry{now, grantOf(name, owner, 1, now)}); });
    now += kHour;
    pair.master.epoch = 1;
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        t.addEntry(Entry{now, grantOf(deriveSlot(AliasQuery{"gina"}), owner, 1, now)});
    }));
    pair.master.epoch = 2;
    CHECK_THROWS(pair.master.step(pair.published, now - 2 * kHour, [&](Transition& t) {
        t.addEntry(Entry{now - 2 * kHour, grantOf(deriveSlot(AliasQuery{"gina"}), owner, 1, now - 2 * kHour)});
    }));
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        t.addEntry(Entry{now - 2 * kHour, grantOf(deriveSlot(AliasQuery{"gina"}), owner, 1, now - 2 * kHour)});
    }));

    pair.master.cert = pair.master.certify(pair.master.headKey, 0, now - 1);
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        t.addEntry(Entry{now, grantOf(deriveSlot(AliasQuery{"gina"}), owner, 1, now)});
    }));
    pair.sync(now);
}

void checkTokenKeys()
{
    Pair pair;
    std::uint64_t now = kStart;
    const blindrsa::SigningKey token = blindrsa::SigningKey::generate();
    const Bytes spki = token.publicKey().der();
    const DenomKeyBody body{keyDigest(spki), 10, spki, now + kKeyNoticeSeconds, now + kKeyNoticeSeconds + kKeyIssueSeconds,
        now + kKeyNoticeSeconds + kKeyIssueSeconds + kKeyAcceptSeconds};
    const RootSigned doc = pair.master.rootDoc(kDenomKeyDomain, encodeDenomKeyBody(body));

    DenomKeyBody misnamed = body;
    misnamed.keyId = keyDigest(misnamed.keyId);
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        t.addEntry(Entry{now, DenomKey{pair.master.rootDoc(kDenomKeyDomain, encodeDenomKeyBody(misnamed))}});
    }));
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        t.addEntry(Entry{now, DenomKey{RootSigned{doc.body, signBody(pair.master.headKey, kDenomKeyDomain, doc.body)}}});
    }));
    pair.master.step(pair.published, now, [&](Transition& t) { t.addEntry(Entry{now, DenomKey{doc}}); });

    now += kHour;
    const blindrsa::SigningKey twin = blindrsa::SigningKey::generate();
    const auto window = [](DenomKeyBody key, const std::uint64_t issueFrom) {
        key.issueFrom = issueFrom;
        key.issueUntil = issueFrom + kKeyIssueSeconds;
        key.acceptUntil = key.issueUntil + kKeyAcceptSeconds;
        return key;
    };
    DenomKeyBody overlap = window(body, now + kKeyNoticeSeconds);
    overlap.spki = twin.publicKey().der();
    overlap.keyId = keyDigest(overlap.spki);
    CHECK_THROWS(pair.master.step(pair.published, now, [&](Transition& t) {
        t.addEntry(Entry{now, DenomKey{pair.master.rootDoc(kDenomKeyDomain, encodeDenomKeyBody(overlap))}});
    }));

    pair.master.step(pair.published, now, [&](Transition& t) {
        t.addEntry(Entry{now, grantOf(deriveSlot(AliasQuery{"hank"}), Holder().owner(deriveSlot(AliasQuery{"hank"}).slot), 1, now)});
    });
    now += kHour;
    pair.master.step(pair.published, now, [&](Transition& t) {
        t.addEntry(Entry{now, DenomStop{pair.master.rootDoc(kDenomStopDomain, encodeDenomStopBody(body.keyId))}});
    });
    const DenomKeyBody early = window(overlap, now + 1 + kHour);
    CHECK_THROWS(pair.master.step(pair.published, now + 1, [&](Transition& t) {
        t.addEntry(Entry{now + 1, DenomKey{pair.master.rootDoc(kDenomKeyDomain, encodeDenomKeyBody(early))}});
    }));
    const blindrsa::SigningKey fresh = blindrsa::SigningKey::generate();
    DenomKeyBody firstOfValue = window(body, now + 1);
    firstOfValue.valueUsd = 20;
    firstOfValue.spki = fresh.publicKey().der();
    firstOfValue.keyId = keyDigest(firstOfValue.spki);
    pair.master.step(pair.published, now + 1, [&](Transition& t) {
        t.addEntry(Entry{now + 1, DenomKey{pair.master.rootDoc(kDenomKeyDomain, encodeDenomKeyBody(firstOfValue))}});
    });
    const DenomKeyBody replacement = window(overlap, now + 2 + kKeyNoticeSeconds);
    pair.master.step(pair.published, now + 2, [&](Transition& t) {
        t.addEntry(Entry{now + 2, DenomKey{pair.master.rootDoc(kDenomKeyDomain, encodeDenomKeyBody(replacement))}});
    });
    const auto ownValue = [&window](const DenomKeyBody& base, const std::uint64_t valueUsd, const std::uint64_t from) {
        DenomKeyBody key = window(base, from);
        key.valueUsd = valueUsd;
        key.spki = blindrsa::SigningKey::generate().publicKey().der();
        key.keyId = keyDigest(key.spki);
        return key;
    };
    DenomKeyBody shorterAccept = ownValue(body, 50, now + 3);
    shorterAccept.acceptUntil -= kYearSeconds;
    pair.master.step(pair.published, now + 3, [&](Transition& t) {
        t.addEntry(Entry{now + 3, DenomKey{pair.master.rootDoc(kDenomKeyDomain, encodeDenomKeyBody(shorterAccept))}});
    });
    DenomKeyBody longerAccept = ownValue(body, 100, now + 4);
    longerAccept.acceptUntil += 1;
    CHECK_THROWS(pair.master.step(pair.published, now + 4, [&](Transition& t) {
        t.addEntry(Entry{now + 4, DenomKey{pair.master.rootDoc(kDenomKeyDomain, encodeDenomKeyBody(longerAccept))}});
    }));
    pair.sync(now + 3);
    CHECK(pair.mirror.denomKeys().size() == 4);

    const std::uint64_t laterSeq = pair.published.head().seq + 10;
    CHECK_THROWS(pair.master.step(pair.published, now + 5, [&](Transition& t) {
        t.addEntry(Entry{now + 5, RulesChange{pair.master.rootDoc(kRulesDomain,
            encodeRulesBody(RulesBody{kKnownRulesVersion + 1, laterSeq, kFirstPrices}))}});
    }));
}

void checkReopen()
{
    testutil::ScratchDir dir("registry-reopen");
    Publisher master;
    const std::filesystem::path file = dir.path() / "master.db";
    Head head;
    {
        Registry registry(file, publicKeyOf(master.root));
        const NameSlot name = deriveSlot(AliasQuery{"judy"});
        master.step(registry, kStart, [&](Transition& t) {
            t.addEntry(Entry{kStart, grantOf(name, Holder().owner(name.slot), 1, kStart)});
            t.putCell(makeCell(cellKeys(Holder().nameSeed), 1, kStart, Bytes{1}));
        });
        head = registry.head();
    }
    Registry reopened(file, publicKeyOf(master.root));
    CHECK(reopened.head() == head);
    CHECK(reopened.slotCount() == 1);
    CHECK(reopened.cellCount() == 1);
}

}  // namespace

int main()
try {
    checkGrantAndMirror();
    checkRecordsAndLifecycle();
    checkTransfer();
    checkCatchUp();
    checkCells();
    checkMirrorRefusals();
    checkEpochAndTime();
    checkTokenKeys();
    checkReopen();
    return 0;
} catch (...) {
    return testutil::failed();
}
