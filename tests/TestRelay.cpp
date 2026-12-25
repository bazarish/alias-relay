// Bazarish project (c) 2026
#include "Messages.hpp"
#include "Mirror.hpp"
#include "PublicPage.hpp"
#include "ReadApi.hpp"
#include "RegistryKit.hpp"
#include "RelayKey.hpp"
#include "StatusPage.hpp"
#include "TestUtil.hpp"

#include "bazarish/Clock.hpp"
#include "bazarish/HttpClient.hpp"
#include "bazarish/Log.hpp"
#include "bazarish/RegistryCbor.hpp"

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <vector>

using namespace registrykit;

namespace {

constexpr char kMasterName[] = "master.b32.i2p";
constexpr std::chrono::seconds kPeriod{30};
constexpr std::uint64_t kStep = 60;

std::atomic<std::uint64_t> gNow{kStart};

std::uint64_t testNow()
{
    return gNow.load();
}

// Stands in for the master over I2P: it asks the master's API directly.
struct FakeMaster {
    explicit FakeMaster(ReadApi& api) : api(api) {}

    MasterFetch fetch()
    {
        return [this](const std::string& target) {
            MasterAnswer answer;
            if (!online) {
                answer.error = "the master's lease set was not found";
                return answer;
            }
            http::Request request;
            request.method = "GET";
            request.target = target;
            request.path = target.substr(0, target.find('?'));
            ++asked;
            if (target.starts_with("/api/update")) {
                ++updates;
            }
            const http::Response response = api.answer(request);
            answer.status = response.status;
            answer.body = response.body;
            return answer;
        };
    }

    ReadApi& api;
    std::atomic<bool> online{true};
    std::atomic<int> updates{0};
    std::atomic<int> asked{0};
};

struct Stand {
    testutil::ScratchDir dir{"relay"};
    Publisher master;
    Registry published{dir.path() / "master.db", publicKeyOf(master.root)};
    Registry relayed{dir.path() / "relay.db", publicKeyOf(master.root)};
    RequestStats masterStats;
    ReadApi masterApi{published, masterStats, testNow};
    FakeMaster proxy{masterApi};
    Mirror mirror{relayed, MirrorSource{kMasterName, true, proxy.fetch()}, {}, kPeriod, testNow};
};

// Another node of the shared list: its own registry, read through its own read API.
struct Node {
    Node(const std::filesystem::path& file, Publisher& master) : registry(file, publicKeyOf(master.root)) {}
    Registry registry;
    RequestStats stats;
    ReadApi api{registry, stats, testNow};
    FakeMaster proxy{api};
};

void grantOne(Stand& stand, const std::string& name)
{
    gNow += kStep;
    const std::uint64_t now = gNow;
    const NameSlot slot = deriveSlot(AliasQuery{name});
    stand.master.step(stand.published, now, [&](Transition& t) {
        t.addEntry(Entry{now, Grant{slot.slot, publicKeyOf(Holder().owner(slot.slot)),
            priceOf(kFirstPrices, slot.slot.length), now + kYearSeconds, receipt()}});
    });
}

void checkMirrorFollows()
{
    Stand stand;
    stand.mirror.pollOnce();
    CHECK(stand.mirror.status().lastContact.has_value());
    CHECK(!stand.mirror.status().stuckAtSeq.has_value());
    CHECK(stand.relayed.head().seq == 0);

    grantOne(stand, "alice");
    grantOne(stand, "bob");
    stand.mirror.pollOnce();
    CHECK(stand.relayed.head() == stand.published.head());
    CHECK(stand.mirror.status().lastApplied.has_value());

    grantOne(stand, "carol");
    stand.mirror.pollOnce();
    CHECK(stand.relayed.head() == stand.published.head());
    stand.mirror.pollOnce();
    CHECK(!stand.mirror.status().stuckAtSeq.has_value());
    CHECK(stand.relayed.slotCount() == 3);

    const RelayHealth healthy = healthOf(stand.mirror.status(), testNow(), kPeriod);
    CHECK(healthy.chainOk && healthy.masterOk);

    stand.proxy.online = false;
    gNow += kSilentRounds * kPeriod.count() + kStep;
    stand.mirror.pollOnce();
    const RelayHealth silent = healthOf(stand.mirror.status(), testNow(), kPeriod);
    CHECK(silent.chainOk && !silent.masterOk);
    CHECK(!stand.mirror.status().lastError.empty());
    CHECK(stand.relayed.slotCount() == 3);

    const std::optional<std::uint64_t> contact = stand.mirror.status().lastContact;
    CHECK(contact.has_value() && *contact < testNow());
    const Mirror restarted{stand.relayed, MirrorSource{kMasterName, true, stand.proxy.fetch()}, {}, kPeriod, testNow};
    CHECK(restarted.status().lastContact == contact);
}

void checkMirrorStopsOnForgery()
{
    Stand stand;
    grantOne(stand, "dave");
    stand.mirror.pollOnce();
    const Head good = stand.relayed.head();

    Publisher impostor(Identity::generate());
    Registry forged(stand.dir.path() / "forged.db", publicKeyOf(impostor.root));
    for (const char* const name : {"erin", "ivan"}) {
        gNow += kStep;
        const std::uint64_t now = gNow;
        const NameSlot slot = deriveSlot(AliasQuery{name});
        impostor.step(forged, now, [&](Transition& t) {
            t.addEntry(Entry{now, Grant{slot.slot, publicKeyOf(Holder().owner(slot.slot)),
                priceOf(kFirstPrices, slot.slot.length), now + kYearSeconds, receipt()}});
        });
    }
    RequestStats stats;
    ReadApi forgedApi(forged, stats, testNow);
    FakeMaster forgedMaster(forgedApi);
    Mirror misled(stand.relayed, MirrorSource{kMasterName, true, forgedMaster.fetch()}, {}, kPeriod, testNow);
    misled.pollOnce();
    CHECK(misled.status().stuckAtSeq.has_value());
    CHECK(!healthOf(misled.status(), testNow(), kPeriod).chainOk);
    CHECK(stand.relayed.head() == good);

    grantOne(stand, "frank");
    misled.pollOnce();
    CHECK(stand.relayed.head() == good);
    stand.mirror.pollOnce();
    CHECK(stand.relayed.head() == stand.published.head());
}

void checkSharedList()
{
    Stand stand;
    Node near(stand.dir.path() / "near.db", stand.master);
    Node far(stand.dir.path() / "far.db", stand.master);
    Mirror nearMirror{near.registry, MirrorSource{kMasterName, true, stand.proxy.fetch()}, {}, kPeriod, testNow};
    const auto shared = [&]() {
        return std::vector<MirrorSource>{MirrorSource{kMasterName, true, stand.proxy.fetch()},
            MirrorSource{"near", false, near.proxy.fetch()}, MirrorSource{"far", false, far.proxy.fetch()}};
    };
    Registry follower(stand.dir.path() / "follower.db", publicKeyOf(stand.master.root));
    Mirror mirror{follower, std::nullopt, shared(), kPeriod, testNow};

    grantOne(stand, "ivan");
    nearMirror.pollOnce();
    stand.proxy.online = false;
    mirror.pollOnce();
    CHECK(follower.head() == stand.published.head());
    CHECK(mirror.status().lastSource == "near");
    CHECK(mirror.status().peersAnswering == std::optional<std::size_t>(2));
    CHECK(mirror.status().peersKnown == 2);
    CHECK(peersText(mirror.status()) == "in touch with 2 of 2 nodes of the shared list");

    stand.proxy.online = true;
    grantOne(stand, "jana");
    nearMirror.pollOnce();
    const int masterUpdates = stand.proxy.updates.load();
    mirror.pollOnce();
    CHECK(follower.head() == stand.published.head());
    CHECK(stand.proxy.updates.load() == masterUpdates);
    CHECK(mirror.status().lastContact == std::optional<std::uint64_t>(testNow()));

    grantOne(stand, "karl");
    mirror.pollOnce();
    CHECK(follower.head() == stand.published.head());
    CHECK(mirror.status().lastSource == kMasterName);
    nearMirror.pollOnce();

    stand.proxy.online = false;
    near.proxy.online = false;
    far.proxy.online = false;
    gNow += kSilentRounds * kPeriod.count() + kStep;
    mirror.pollOnce();
    CHECK(mirror.status().peersAnswering == std::optional<std::size_t>(0));
    CHECK(peersText(mirror.status()) == "no other node answers either");

    near.proxy.online = true;
    stand.proxy.online = true;
    grantOne(stand, "lena");
    nearMirror.pollOnce();
    stand.proxy.online = false;
    const MasterFetch liar = [&near](const std::string& target) {
        MasterAnswer answer = near.proxy.fetch()(target);
        if (target.starts_with("/api/update")) {
            answer.body = "not an update";
        }
        return answer;
    };
    Mirror misled{follower, std::nullopt, {MirrorSource{"liar", false, liar}}, kPeriod, testNow};
    misled.pollOnce();
    CHECK(!misled.status().stuckAtSeq.has_value());
    CHECK(misled.status().lastError.find("does not check out") != std::string::npos);
    CHECK(follower.head().seq < stand.published.head().seq);

    const MasterFetch forger = [&near](const std::string& target) {
        MasterAnswer answer = near.proxy.fetch()(target);
        if (target.find("/api/head") != std::string::npos) {
            answer.body.back() ^= 1;
        }
        return answer;
    };
    Mirror picky{follower, std::nullopt,
        {MirrorSource{"forger", false, forger}, MirrorSource{"near", false, near.proxy.fetch()}}, kPeriod, testNow};
    picky.pollOnce();
    CHECK(picky.status().lastSource == "near");
    CHECK(follower.head() == near.registry.head());
    std::printf("TestRelay: a relay follows the shared list and a lying node does not stop it\n");
}

void checkSelfLeftOut()
{
    Stand stand;
    Node near(stand.dir.path() / "near.db", stand.master);
    Mirror nearMirror{near.registry, MirrorSource{kMasterName, true, stand.proxy.fetch()}, {}, kPeriod, testNow};
    Registry follower(stand.dir.path() / "follower.db", publicKeyOf(stand.master.root));
    RequestStats ownStats;
    const std::string node = "0123456789abcdef";
    ReadApi own{follower, ownStats, testNow, {}, node};
    FakeMaster itself{own};
    Mirror mirror{follower, std::nullopt,
        {MirrorSource{kMasterName, true, stand.proxy.fetch()}, MirrorSource{"itself", false, itself.fetch()},
            MirrorSource{"near", false, near.proxy.fetch()}},
        kPeriod, testNow, node};

    grantOne(stand, "olga");
    nearMirror.pollOnce();
    stand.proxy.online = false;
    mirror.pollOnce();
    CHECK(follower.head() == stand.published.head());
    CHECK(mirror.status().lastSource == "near");
    CHECK(mirror.status().peersKnown == 1);
    CHECK(mirror.status().peersAnswering == std::optional<std::size_t>(1));
    const int askedOnce = itself.asked.load();
    CHECK(askedOnce == 1);
    mirror.pollOnce();
    CHECK(itself.asked.load() == askedOnce);

    http::Request mine;
    mine.method = "GET";
    mine.path = "/api/head";
    mine.target = "/api/head?node=" + node;
    CHECK(own.answer(mine).status == kMisdirectedStatus);
    std::printf("TestRelay: a relay finds itself in the shared list and leaves itself out\n");
}

void checkLinkFallsBack()
{
    Stand stand;
    Node near(stand.dir.path() / "near.db", stand.master);
    Mirror nearMirror{near.registry, MirrorSource{kMasterName, true, stand.proxy.fetch()}, {}, kPeriod, testNow};
    RequestStats linkStats;
    ReadApi linkApi{stand.published, linkStats, testNow};
    FakeMaster link{linkApi};
    Registry follower(stand.dir.path() / "follower.db", publicKeyOf(stand.master.root));
    Mirror mirror{follower, MirrorSource{"sync", true, link.fetch()},
        {MirrorSource{kMasterName, true, stand.proxy.fetch()}, MirrorSource{"near", false, near.proxy.fetch()}},
        kPeriod, testNow};

    grantOne(stand, "mira");
    nearMirror.pollOnce();
    stand.proxy.online = false;
    link.online = false;
    mirror.pollOnce();
    CHECK(follower.head().seq == 0);
    CHECK(!mirror.status().peersAnswering.has_value());
    CHECK(peersText(mirror.status()) == "the shared list is not asked yet");

    gNow += kSharedAfterSeconds + kStep;
    mirror.pollOnce();
    CHECK(follower.head() == stand.published.head());
    CHECK(mirror.status().lastSource == "near");
    CHECK(mirror.status().peersAnswering == std::optional<std::size_t>(1));

    link.online = true;
    grantOne(stand, "nora");
    mirror.pollOnce();
    CHECK(follower.head() == stand.published.head());
    CHECK(mirror.status().lastSource == "sync");
    CHECK(!mirror.status().peersAnswering.has_value());
    std::printf("TestRelay: a relay with its own link turns to the shared list after an hour and back\n");
}

void checkConnectionLogged()
{
    Stand stand;
    RequestStats linkStats;
    ReadApi linkApi{stand.published, linkStats, testNow};
    FakeMaster link{linkApi};
    Registry follower(stand.dir.path() / "follower.db", publicKeyOf(stand.master.root));
    Mirror mirror{follower, MirrorSource{"sync", true, link.fetch()},
        {MirrorSource{kMasterName, true, stand.proxy.fetch()}}, kPeriod, testNow};
    std::vector<std::string> connected;
    log::setTap([&connected](log::Level, std::string_view, const std::string_view message) {
        if (message.find("connected to the master") != std::string_view::npos) {
            connected.emplace_back(message);
        }
    });
    const std::string toLink = "relay: connected to the master sync";
    const std::string toShared = std::string("relay: connected to the master ") + kMasterName;

    link.online = false;
    mirror.pollOnce();
    CHECK(connected.empty());
    link.online = true;
    mirror.pollOnce();
    mirror.pollOnce();
    CHECK(connected == std::vector<std::string>{toLink});

    link.online = false;
    gNow += kSharedAfterSeconds + kStep;
    mirror.pollOnce();
    mirror.pollOnce();
    CHECK((connected == std::vector<std::string>{toLink, toShared}));

    link.online = true;
    mirror.pollOnce();
    CHECK((connected == std::vector<std::string>{toLink, toShared, toLink}));
    log::setTap({});
    std::printf("TestRelay: a relay logs the master it is connected to once per connection\n");
}

void checkReadApi()
{
    Stand stand;
    grantOne(stand, "gina");
    stand.mirror.pollOnce();
    RequestStats stats;
    ReadApi api(stand.relayed, stats, testNow, {}, {},
        [&stand] { return relayStatus(stand.mirror.status(), testNow(), kPeriod); });
    http::Server server(http::Server::Options{});
    api.mount(server);
    const int port = server.start();

    const auto get = [port](const std::string& target) {
        http::ClientRequest request;
        request.method = "GET";
        request.target = target;
        return http::request("127.0.0.1", port, request, http::ClientOptions{});
    };
    const http::ClientResponse head = get("/api/head");
    CHECK(head.status == 200);
    CHECK(decodeHead(decodeSignedHead(Bytes(head.body.begin(), head.body.end())).head) == stand.relayed.head());

    const NameSlot gina = deriveSlot(AliasQuery{"gina"});
    const http::ClientResponse slot = get("/api/slot/4/" + toHex(gina.slot.id));
    CHECK(slot.status == 200);
    const nlohmann::json answer = parseCanonicalCbor(Bytes(slot.body.begin(), slot.body.end()));
    const Bytes leaf(answer.at("leaf").get_binary().begin(), answer.at("leaf").get_binary().end());
    CHECK(sparseRootOf(slotKey(gina.slot), sparseLeafHash(slotKey(gina.slot), leaf), proofFromJson(answer.at("proof")))
        == stand.relayed.head().stateRoot);

    const NameSlot nobody = deriveSlot(AliasQuery{"nobody"});
    const http::ClientResponse absent = get("/api/slot/6/" + toHex(nobody.slot.id));
    const nlohmann::json none = parseCanonicalCbor(Bytes(absent.body.begin(), absent.body.end()));
    CHECK(!none.contains("leaf"));
    CHECK(sparseRootOf(slotKey(nobody.slot), std::nullopt, proofFromJson(none.at("proof"))) == stand.relayed.head().stateRoot);

    CHECK(get("/api/log?from=0&count=10").status == 200);

    const http::ClientResponse statusAnswer = get("/api/status");
    CHECK(statusAnswer.status == 200);
    const nlohmann::json status = parseCanonicalCbor(Bytes(statusAnswer.body.begin(), statusAnswer.body.end()));
    CHECK(status.at("role") == "relay");
    CHECK(status.at("head").at("seq") == stand.relayed.head().seq);
    CHECK(status.at("startedAt") == testNow());
    CHECK(status.at("master").at("ok") == true);
    CHECK(status.at("master").at("contact") == *stand.mirror.status().lastContact);
    CHECK(status.at("chain").at("ok") == true);
    CHECK(!status.at("chain").contains("stuckAt"));
    CHECK(status.at("keys").at("issuing") == 0);
    CHECK(status.at("counts").at("aliases") == stand.relayed.activeSlotCount(testNow()));
    CHECK(status.at("counts").at("aliases") > 0);
    CHECK(status.at("counts").at("cells") == stand.relayed.cellCount());
    CHECK(get("/api/log?from=0&count=100000").status == 400);
    CHECK(get("/api/slot/4/zz").status == 400);
    CHECK(get("/api/slot/" + toHex(gina.slot.id)).status == 400);
    CHECK(get("/api/slot/0/" + toHex(gina.slot.id)).status == 400);
    CHECK(get("/api/slot/17/" + toHex(gina.slot.id)).status == 400);
    CHECK(get("/api/update?since=999").status == 409);
    const auto wholeHeadSeq = [&get]() {
        const http::ClientResponse whole = get("/api/update?since=0");
        CHECK(whole.status == 200);
        return decodeHead(decodeUpdate(Bytes(whole.body.begin(), whole.body.end())).head.head).seq;
    };
    CHECK(get("/api/update?since=0").body == get("/api/update?since=0").body);
    CHECK(wholeHeadSeq() == stand.relayed.head().seq);
    grantOne(stand, "hugo");
    stand.mirror.pollOnce();
    CHECK(wholeHeadSeq() == stand.relayed.head().seq);
    CHECK(stand.relayed.slotCount() == 2);
    CHECK(get("/api/nothing").status == 404);

    const std::map<std::string, RequestStats::Count> counts = stats.counts(testNow());
    CHECK(counts.at("head").total == 1);
    CHECK(counts.at("slot").total == 6);
    CHECK(counts.at("unknown").total == 1);
    server.stop();
}

void checkStatusPage()
{
    Stand stand;
    grantOne(stand, "hank");
    stand.mirror.pollOnce();
    const std::filesystem::path web = std::filesystem::path(BAZARISH_RELAY_WEB_DIR);
    WebAssets assets(web);
    RequestStats stats;
    stats.note("slot", testNow());
    const std::string admin = Identity::generate().fingerprint();
    StatusPage page(assets, stand.relayed, stand.mirror, stats, kPeriod, testNow,
        RelayFacts{admin, "relay.b32.i2p#" + admin, kMasterName, stand.dir.path(), [] { return true; }});
    const std::string html = page.render();
    CHECK(html.find("Everything is in order") != std::string::npos);
    CHECK(html.find("<!--") == std::string::npos);
    CHECK(html.find("{{") == std::string::npos);
    CHECK(html.find("<td>slot</td><td>1</td><td>1</td>") != std::string::npos);
    CHECK(html.find("<li><span>Active names</span><b>1</b></li>") != std::string::npos);
    CHECK(html.find(" MiB now, ") != std::string::npos);
    CHECK(html.find(" MiB held, ") != std::string::npos);

    http::Server::Options options;
    http::Server server(options);
    page.mount(server);
    const auto ask = [&server](const std::string& method, const std::string& path) {
        http::Request request;
        request.method = method;
        request.path = path;
        request.target = path;
        std::optional<http::Response> answer;
        server.dispatch(request, [&answer](http::Response response) { answer = std::move(response); });
        return *answer;
    };
    CHECK(ask("GET", "/").headers.at("Location") == "/login");
    CHECK(ask("GET", "/log").headers.at("Location") == "/login");
    const http::Response signIn = ask("GET", "/login");
    CHECK(signIn.status == 200 && signIn.body.find("{{") == std::string::npos);
    CHECK(signIn.body.find("<!--") == std::string::npos);
    CHECK(ask("POST", "/login").status == 401);

    const std::string log = page.renderLog("");
    CHECK(log.find("<td>grant</td>") != std::string::npos);
    CHECK(log.find("hank") == std::string::npos);
    CHECK(log.find("{{") == std::string::npos);
    CHECK(log.find("<!--") == std::string::npos);
    CHECK(page.renderLog("junk") == log);
    CHECK(page.renderLog("0").find("<td colspan=\"5\">empty</td>") != std::string::npos);

    const Identity key = Identity::generate();
    const nlohmann::json view = parseCanonicalCbor(signView(key, stand.relayed.head(), stand.mirror.status(), testNow()));
    const Bytes body(view.at("body").get_binary().begin(), view.at("body").get_binary().end());
    CHECK(verifyBody(ownerKeyFromJson(view.at("key")), kViewDomain, body, signatureFromJson(view.at("sig"))));
}

void checkPublicPage()
{
    Stand stand;
    grantOne(stand, "ivan");
    stand.mirror.pollOnce();
    const std::filesystem::path web = std::filesystem::path(BAZARISH_RELAY_WEB_DIR) / "public";
    const Messages messages(web / "messages.json");
    PublicPage page(web, stand.relayed, stand.mirror, kPeriod, testNow);
    for (const Language& language : messages.languages()) {
        const std::string html = page.render(language.code);
        CHECK(html.find("<html lang=\"" + language.code + "\"") != std::string::npos);
        CHECK(html.find("{{") == std::string::npos);
        CHECK(html.find("<!--") == std::string::npos);
        CHECK(html.find("<b>1</b>") != std::string::npos);
        CHECK(html.find("ivan") == std::string::npos);
    }
    CHECK(page.render("en").find("All is well") != std::string::npos);
    CHECK(page.render("en").find("<br>less than a minute ago</b>") != std::string::npos);
    CHECK(page.render("ar").find("dir=\"rtl\"") != std::string::npos);

    http::Server::Options options;
    http::Server server(options);
    page.mount(server);
    const auto ask = [&server](const std::string& target) {
        http::Request request;
        request.method = "GET";
        request.target = target;
        request.path = target.substr(0, target.find('?'));
        std::optional<http::Response> answer;
        server.dispatch(request, [&answer](http::Response response) { answer = std::move(response); });
        return *answer;
    };
    CHECK(ask("/").body.find("<html lang=\"en\"") != std::string::npos);
    CHECK(ask("/?lang=ru").body.find("<html lang=\"ru\"") != std::string::npos);
    CHECK(ask("/?lang=xx").body.find("<html lang=\"en\"") != std::string::npos);
    CHECK(ask("/?lang=ru").body.find("href=\"/?lang=ar\"") != std::string::npos);
    CHECK(ask("/?lang=ru").headers.count("Set-Cookie") == 0);
    CHECK(ask("/lang/ar").status == 404);
    CHECK(ask("/style.css").status == 200);
    CHECK(ask("/page.html").status == 404);
    CHECK(ask("/messages.json").status == 404);

    stand.proxy.online = false;
    gNow += kSilentRounds * kPeriod.count() + kStep;
    stand.mirror.pollOnce();
    const std::string silent = page.render("en");
    CHECK(silent.find("The master does not answer") != std::string::npos);
    CHECK(silent.find("<br>2 min ago</b>") != std::string::npos);
    gNow += kSecondsPerDay;
    CHECK(page.render("ru").find("<br>1 д 0 ч назад</b>") != std::string::npos);
}

}  // namespace

int main()
try {
    checkMirrorFollows();
    checkMirrorStopsOnForgery();
    checkSharedList();
    checkSelfLeftOut();
    checkLinkFallsBack();
    checkConnectionLogged();
    checkReadApi();
    checkStatusPage();
    checkPublicPage();
    return 0;
} catch (...) {
    return testutil::failed();
}
