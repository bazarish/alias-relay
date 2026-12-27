// Bazarish project (c) 2026
#include "bazarish/RegistryAnchors.hpp"
#include "MasterOverI2p.hpp"
#include "Mirror.hpp"
#include "PublicPage.hpp"
#include "ReadApi.hpp"
#include "RelayKey.hpp"
#include "StatusPage.hpp"

#include "bazarish/Address.hpp"
#include "bazarish/Bytes.hpp"
#include "bazarish/HttpServer.hpp"
#include "bazarish/I2p.hpp"
#include "bazarish/I2pAddress.hpp"
#include "bazarish/I2pFront.hpp"
#include "bazarish/Log.hpp"
#include "bazarish/SealedPeer.hpp"
#include "bazarish/WebAssets.hpp"

#include <atomic>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <map>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace bazarish;
using namespace bazarish::registry;

constexpr char kLocalHost[] = "127.0.0.1";
constexpr int kAdminPort = 8466;
constexpr std::chrono::seconds kPollPeriod{30};
constexpr std::size_t kNodeIdBytes = 16;
constexpr char kSharedListName[] = "the built-in master and relays";
constexpr char kDefaultStateDir[] = "/var/lib/bazarish-alias-relay";
constexpr char kDefaultKeyFile[] = "/var/lib/bazarish-alias-relay/relay.key";
constexpr char kDefaultWebDir[] = "/usr/share/bazarish-alias-relay/web";
constexpr char kPublicFolder[] = "public";
constexpr char kRouterDir[] = "i2p";
constexpr char kDatabaseFile[] = "registry.db";
constexpr std::chrono::milliseconds kSignalPoll{200};
constexpr int kUsageError = 2;
constexpr int kMaxPort = 65535;

constexpr char kUsage[]
    = "usage: bazarish-alias-relay [--key <file>] [--master <host.b32.i2p>] [--sam <host:port>]\n"
      "                            [--admin <fingerprint>] [--public <port>] [--public-web <dir>]\n"
      "                            [--state <dir>] [--web <dir>]\n"
      "  --key     the relay's key file; a missing one is made (default %s)\n"
      "  --master  the master's sync address given by its operator; without it the relay follows the built-in\n"
      "            master and relays, and with it it turns to them after an hour without the master\n"
      "  --sam     reach I2P through this SAM bridge instead of the built-in router\n"
      "  --admin   the account fingerprint that signs in to the admin page on 127.0.0.1:%d;\n"
      "            without it there is no admin page\n"
      "  --public  serve the read-only public status page on 127.0.0.1:<port>;\n"
      "            without it there is no public page\n"
      "  --public-web  the public page's own files (default the public folder of --web)\n"
      "  --state   where the registry and the router keep their files (default %s)\n"
      "  --web     the web pages' files (default %s)\n";

const char* const kOptions[] = {"--key", "--master", "--sam", "--admin", "--public", "--public-web", "--state", "--web"};

std::atomic<bool> gStop{false};

void onSignal(int)
{
    gStop = true;
}

std::uint64_t unixNow()
{
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}

int usage()
{
    std::fprintf(stderr, kUsage, kDefaultKeyFile, kAdminPort, kDefaultStateDir, kDefaultWebDir);
    return kUsageError;
}

std::optional<std::map<std::string, std::string>> parseArgs(const int argc, char** argv)
{
    std::map<std::string, std::string> given;
    for (int i = 1; i < argc; i += 2) {
        const std::string name = argv[i];
        if (std::find(std::begin(kOptions), std::end(kOptions), name) == std::end(kOptions) || i + 1 >= argc
            || given.contains(name)) {
            return std::nullopt;
        }
        given[name] = argv[i + 1];
    }
    return given;
}

std::string valueOr(const std::map<std::string, std::string>& given, const std::string& name, const std::string& fallback)
{
    const auto found = given.find(name);
    return found == given.end() ? fallback : found->second;
}

std::optional<int> portOf(const std::string& text)
{
    int port = 0;
    const char* const end = text.data() + text.size();
    const auto [last, error] = std::from_chars(text.data(), end, port);
    if (text.empty() || error != std::errc() || last != end || port <= 0 || port > kMaxPort) {
        return std::nullopt;
    }
    return port;
}

std::optional<std::pair<std::string, int>> hostPort(const std::string& text)
{
    const std::size_t colon = text.rfind(':');
    if (colon == std::string::npos || colon == 0) {
        return std::nullopt;
    }
    const std::optional<int> port = portOf(text.substr(colon + 1));
    if (!port.has_value()) {
        return std::nullopt;
    }
    return std::make_pair(text.substr(0, colon), *port);
}

i2p::EndpointConfig dialer(const std::string& target)
{
    i2p::EndpointConfig config;
    config.privacy = i2p::Privacy::eMax;
    config.published = false;
    config.target = target;
    return config;
}

std::vector<MirrorSource> sharedList(const std::shared_ptr<i2p::Endpoint>& endpoint)
{
    const auto peers = std::make_shared<peer::Client>(peer::Padding::eNone);
    std::vector<MirrorSource> sources;
    for (const std::string& host : builtInHosts()) {
        sources.push_back(
            MirrorSource{peer::parseAddress(host).host, host == masterPeerAddress(), nodeOverI2p(endpoint, peers, host)});
    }
    return sources;
}

}  // namespace

int main(int argc, char** argv)
try {
    const std::optional<std::map<std::string, std::string>> given = parseArgs(argc, argv);
    if (!given.has_value()) {
        return usage();
    }
    log::setComponent("alias-relay");
    const std::string master = valueOr(*given, "--master", {});
    if (!master.empty() && !isB32I2pHost(master)) {
        std::fprintf(stderr, "--master is a .b32.i2p host\n");
        return kUsageError;
    }
    const std::string source = master.empty() ? std::string(kSharedListName) : master;
    std::optional<int> publicPort;
    if (const auto asked = given->find("--public"); asked != given->end()) {
        publicPort = portOf(asked->second);
        if (!publicPort.has_value()) {
            std::fprintf(stderr, "--public is a port\n");
            return kUsageError;
        }
    }
    const std::string admin = valueOr(*given, "--admin", {});
    if (!admin.empty() && !isFingerprint(admin)) {
        std::fprintf(stderr, "--admin is an account fingerprint\n");
        return kUsageError;
    }
    i2p::RouterConfig routerConfig;
    if (const auto sam = given->find("--sam"); sam != given->end()) {
        const std::optional<std::pair<std::string, int>> bridge = hostPort(sam->second);
        if (!bridge.has_value()) {
            std::fprintf(stderr, "--sam is <host>:<port>\n");
            return kUsageError;
        }
        routerConfig.backend = i2p::Backend::eSam;
        routerConfig.samHost = bridge->first;
        routerConfig.samControlPort = bridge->second;
    }
    const fs::path stateDir(valueOr(*given, "--state", kDefaultStateDir));
    const fs::path webDir(valueOr(*given, "--web", kDefaultWebDir));
    const auto publicWebGiven = given->find("--public-web");
    const fs::path publicWeb
        = publicWebGiven == given->end() ? webDir / kPublicFolder : fs::path(publicWebGiven->second);
    fs::create_directories(stateDir);

    const RelayKey key = loadOrMakeRelayKey(valueOr(*given, "--key", kDefaultKeyFile));
    Registry registry(stateDir / kDatabaseFile, builtInRoot());
    RequestStats stats;

    routerConfig.dataDir = stateDir / kRouterDir;
    routerConfig.role = i2p::Role::eServer;
    i2p::Router router(routerConfig);
    std::vector<std::shared_ptr<i2p::Endpoint>> dialers{router.createEndpoint(dialer({}))};
    std::optional<MirrorSource> link;
    if (!master.empty()) {
        dialers.push_back(router.createEndpoint(dialer(master)));
        link = MirrorSource{master, true, masterOverI2p(dialers.back(), master)};
    }
    const std::string node = toHex(randomBytes(kNodeIdBytes));
    Mirror mirror(registry, std::move(link), sharedList(dialers.front()), kPollPeriod, unixNow, node);

    http::Server::Options innerOptions;
    http::Server inner(innerOptions);
    ReadApi api(registry, stats, unixNow, [&registry, &mirror, &key]() -> std::optional<Bytes> {
        return signView(key.node->identity, registry.head(), mirror.status(), unixNow());
    }, node, [&mirror] { return relayStatus(mirror.status(), unixNow(), kPollPeriod); });
    api.mount(inner);

    http::Server::Options faceOptions;
    faceOptions.host = kLocalHost;
    http::Server face(faceOptions);
    peer::serve(face, [&key] { return key.node; }, inner);
    const int facePort = face.start();
    I2pFront front(router, key.destination, kLocalHost, facePort, false);
    const std::string address = peer::formatAddress(peer::Address{front.host(), key.node->identity.fingerprint()});

    std::optional<WebAssets> assets;
    std::optional<StatusPage> page;
    std::optional<http::Server> adminServer;
    if (!admin.empty()) {
        assets.emplace(webDir);
        page.emplace(*assets, registry, mirror, stats, kPollPeriod, unixNow,
            RelayFacts{admin, address, source, stateDir, [&front] { return front.ready(); }});
        http::Server::Options adminOptions;
        adminOptions.host = kLocalHost;
        adminOptions.port = kAdminPort;
        adminOptions.denyFraming = true;
        adminServer.emplace(adminOptions);
        page->mount(*adminServer);
        adminServer->start();
    }

    std::optional<PublicPage> publicPage;
    std::optional<http::Server> publicServer;
    if (publicPort.has_value()) {
        publicPage.emplace(publicWeb, registry, mirror, kPollPeriod, unixNow);
        http::Server::Options publicOptions;
        publicOptions.host = kLocalHost;
        publicOptions.port = *publicPort;
        publicOptions.denyFraming = true;
        publicServer.emplace(publicOptions);
        publicPage->mount(*publicServer);
        publicServer->start();
    }

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    log::info("relay: {} serves head {}, master {}", address, registry.head().seq, source);
    if (adminServer.has_value()) {
        log::info("relay: admin page on {}:{} for {}", kLocalHost, kAdminPort, admin);
    } else {
        log::info("relay: no --admin, no admin page");
    }
    if (publicServer.has_value()) {
        log::info("relay: public page on {}:{}", kLocalHost, *publicPort);
    }
    mirror.start();
    while (!gStop) {
        std::this_thread::sleep_for(kSignalPoll);
    }
    for (const std::shared_ptr<i2p::Endpoint>& endpoint : dialers) {
        endpoint->stop();
    }
    mirror.stop();
    if (publicServer.has_value()) {
        publicServer->stop();
    }
    if (adminServer.has_value()) {
        adminServer->stop();
    }
    front.stop();
    face.stop();
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "alias-relay: %s\n", error.what());
    return 1;
}
