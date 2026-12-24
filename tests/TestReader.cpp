// Bazarish project (c) 2026
#include "ReadApi.hpp"
#include "RegistryKit.hpp"
#include "TestUtil.hpp"

#include "bazarish/Descriptor.hpp"
#include "bazarish/KeyedSeal.hpp"
#include "bazarish/RegistryReader.hpp"

using namespace registrykit;

namespace {

std::shared_ptr<HeadFloor> freshFloor()
{
    return std::make_shared<HeadFloor>(0, 0, [](std::uint64_t, std::uint64_t) {});
}

constexpr std::uint64_t kHour = 60 * 60;

struct Node {
    Node(const std::filesystem::path& file, const OwnerKey& root) : registry(file, root), api(registry, stats, [] { return kStart; })
    {
    }
    Registry registry;
    RequestStats stats;
    ReadApi api;
    bool silent = false;
    bool lying = false;
    int asked = 0;
};

struct Net {
    testutil::ScratchDir dir{"reader"};
    Publisher master;
    std::map<std::string, std::unique_ptr<Node>> nodes;

    Node& add(const std::string& host)
    {
        nodes[host] = std::make_unique<Node>(dir.path() / (host + ".db"), publicKeyOf(master.root));
        return *nodes[host];
    }

    RegistryGet get()
    {
        return [this](const std::string& host, const std::string& target) -> std::optional<Bytes> {
            Node& node = *nodes.at(host);
            ++node.asked;
            if (node.silent) {
                return std::nullopt;
            }
            http::Request request;
            request.method = "GET";
            request.target = target;
            request.path = target.substr(0, target.find('?'));
            const http::Response response = node.api.answer(request);
            if (response.status != 200) {
                return std::nullopt;
            }
            Bytes body(response.body.begin(), response.body.end());
            if (node.lying) {
                body[body.size() / 2] ^= 1;
            }
            return body;
        };
    }

    void sync(Node& node, const Node& from, const std::uint64_t now)
    {
        if (node.registry.head().seq == from.registry.head().seq) {
            return;
        }
        node.registry.apply(*from.registry.updateSince(node.registry.head().seq), now);
    }
};

std::string descriptorText()
{
    return encodeDescriptor(Descriptor{std::string(64, 'a'), std::string(52, 'b') + ".b32.i2p", Bytes(kLinkKeyBytes, 7)});
}

void checkResolve()
{
    Net net;
    Node& master = net.add("master");
    Node& relay = net.add("relay");
    Node& lagging = net.add("lagging");
    const Holder alice;
    const NameSlot name = deriveSlot(AliasQuery{"alice"});
    const Identity owner = alice.owner(name.slot);
    std::uint64_t now = kStart;
    const std::vector<std::string> hosts = {"master", "relay", "lagging"};

    CHECK_THROWS(resolveName(AliasQuery{"alice"}, hosts, net.get(), publicKeyOf(net.master.root), now, *freshFloor()));
    net.master.step(master.registry, now, [&](Transition& t) {
        t.addEntry(Entry{now, Grant{name.slot, publicKeyOf(owner), priceOf(kFirstPrices, name.slot.length),
            now + kYearSeconds, receipt()}});
    });
    net.sync(lagging, master, now);
    CHECK(resolveName(AliasQuery{"alice"}, hosts, net.get(), publicKeyOf(net.master.root), now, *freshFloor()).state
        == NameState::eNowhere);

    now += kHour;
    net.master.step(master.registry, now, [&](Transition& t) {
        Leaf leaf = *t.leaf(name.slot);
        leaf.record = makeRecord(name, owner, 1, descriptorText());
        leaf.lastSeq = 1;
        t.putLeaf(leaf);
    });
    net.sync(relay, master, now);
    const NameAnswer found = resolveName(AliasQuery{"alice"}, hosts, net.get(), publicKeyOf(net.master.root), now, *freshFloor());
    CHECK(found.state == NameState::eDescriptor);
    CHECK(found.descriptor == descriptorText());
    CHECK(found.head.head == master.registry.head());
    CHECK(resolveName(AliasQuery{"alice", "word"}, hosts, net.get(), publicKeyOf(net.master.root), now, *freshFloor()).state
        == NameState::eNowhere);
    CHECK(resolveName(AliasQuery{"nobody"}, hosts, net.get(), publicKeyOf(net.master.root), now, *freshFloor()).state
        == NameState::eFree);

    master.silent = true;
    relay.lying = true;
    CHECK(resolveName(AliasQuery{"alice"}, hosts, net.get(), publicKeyOf(net.master.root), now, *freshFloor()).state
        == NameState::eNowhere);
    lagging.silent = true;
    CHECK_THROWS(resolveName(AliasQuery{"alice"}, hosts, net.get(), publicKeyOf(net.master.root), now, *freshFloor()));
    master.silent = false;
    relay.lying = false;
    lagging.silent = false;

    CHECK_THROWS(resolveName(AliasQuery{"alice"}, hosts, net.get(), publicKeyOf(Identity::generate()), now, *freshFloor()));

    const std::uint64_t expiry = decodeLeaf(*master.registry.leafBytes(name.slot)).term->expiresAt;
    now = expiry + kHour;
    net.master.step(master.registry, now, [](Transition&) {});
    net.sync(relay, master, now);
    net.sync(lagging, master, now);
    CHECK(resolveName(AliasQuery{"alice"}, hosts, net.get(), publicKeyOf(net.master.root), now, *freshFloor()).state
        == NameState::eNowhere);
    now = expiry + kFreezeSeconds + kHour;
    net.master.step(master.registry, now, [](Transition&) {});
    net.sync(relay, master, now);
    CHECK(resolveName(AliasQuery{"alice"}, hosts, net.get(), publicKeyOf(net.master.root), now, *freshFloor()).state
        == NameState::eFree);
}

void checkLookupAsksSome()
{
    constexpr int kRounds = 60;
    Net net;
    const std::vector<std::string> hosts = {"master", "one", "two", "three", "four"};
    for (const std::string& host : hosts) {
        net.add(host);
    }
    Node& master = *net.nodes.at("master");
    std::uint64_t now = kStart;
    net.master.step(master.registry, now, [](Transition&) {});
    for (const std::string& host : hosts) {
        net.sync(*net.nodes.at(host), master, now);
    }
    const auto lookUp = [&](HeadFloor& floor) {
        for (const std::string& host : hosts) {
            net.nodes.at(host)->asked = 0;
        }
        (void)resolveName(AliasQuery{"nobody"}, hosts, net.get(), publicKeyOf(net.master.root), now, floor);
        std::size_t asked = 0;
        for (const std::string& host : hosts) {
            CHECK(net.nodes.at(host)->asked <= 1);
            asked += static_cast<std::size_t>(net.nodes.at(host)->asked);
        }
        return asked;
    };

    int masterAsked = 0;
    for (int round = 0; round < kRounds; ++round) {
        CHECK(lookUp(*freshFloor()) == kLookupAnswers);
        masterAsked += master.asked;
    }
    CHECK(masterAsked > 0 && masterAsked < kRounds);

    net.nodes.at("one")->silent = true;
    net.nodes.at("two")->lying = true;
    for (int round = 0; round < kRounds; ++round) {
        CHECK(lookUp(*freshFloor()) >= kLookupAnswers);
        CHECK(master.asked + net.nodes.at("three")->asked + net.nodes.at("four")->asked
            == static_cast<int>(kLookupAnswers));
    }

    now += kHour;
    net.master.step(master.registry, now, [](Transition&) {});
    HeadFloor ahead(master.registry.head().epoch, master.registry.head().seq, [](std::uint64_t, std::uint64_t) {});
    for (int round = 0; round < kRounds; ++round) {
        CHECK(lookUp(ahead) >= 1 && master.asked == 1);
    }
    master.silent = true;
    CHECK_THROWS(lookUp(ahead));
}

void checkFork()
{
    Net net;
    Node& one = net.add("one");
    Node& other = net.add("other");
    std::uint64_t now = kStart;
    const NameSlot a = deriveSlot(AliasQuery{"first"});
    const NameSlot b = deriveSlot(AliasQuery{"second"});
    net.master.step(one.registry, now, [&](Transition& t) {
        t.addEntry(Entry{now, Grant{a.slot, publicKeyOf(Holder().owner(a.slot)), priceOf(kFirstPrices, a.slot.length),
            now + kYearSeconds, receipt()}});
    });
    net.master.step(other.registry, now, [&](Transition& t) {
        t.addEntry(Entry{now, Grant{b.slot, publicKeyOf(Holder().owner(b.slot)), priceOf(kFirstPrices, b.slot.length),
            now + kYearSeconds, receipt()}});
    });
    bool conflict = false;
    try {
        (void)resolveName(AliasQuery{"first"}, {"one", "other"}, net.get(), publicKeyOf(net.master.root), now, *freshFloor());
    } catch (const RegistryConflict&) {
        conflict = true;
    }
    CHECK(conflict);

    now += kHour;
    net.master.step(other.registry, now, [&](Transition& t) {
        t.addEntry(Entry{now, Grant{a.slot, publicKeyOf(Holder().owner(a.slot)), priceOf(kFirstPrices, a.slot.length),
            now + kYearSeconds, receipt()}});
    });
    conflict = false;
    try {
        (void)resolveName(AliasQuery{"first"}, {"one", "other"}, net.get(), publicKeyOf(net.master.root), now, *freshFloor());
    } catch (const RegistryConflict&) {
        conflict = true;
    }
    CHECK(conflict);
}

void checkCell()
{
    Net net;
    Node& master = net.add("master");
    const Holder alice;
    const CellKeys keys = cellKeys(alice.nameSeed);
    net.master.step(master.registry, kStart, [&](Transition& t) { t.putCell(makeCell(keys, 1, kStart, Bytes{9})); });
    const CellAnswer read = readCell(keys.cellId, {"master"}, net.get(), publicKeyOf(net.master.root), kStart, *freshFloor());
    CHECK(read.cell.has_value());
    CHECK(openCell(keys.sealSeed, keys.cellId, 1, read.cell->box)->bytes() == Bytes{9});
    CHECK(!readCell(cellKeys(Holder().nameSeed).cellId, {"master"}, net.get(), publicKeyOf(net.master.root), kStart, *freshFloor())
            .cell.has_value());
}

}  // namespace

int main()
try {
    checkResolve();
    checkLookupAsksSome();
    checkFork();
    checkCell();
    return 0;
} catch (...) {
    return testutil::failed();
}
