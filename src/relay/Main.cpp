// Bazarish project (c) 2026
#include "bazarish/RegistryAnchors.hpp"
#include "Mirror.hpp"
#include "ReadApi.hpp"
#include "RelayKey.hpp"
#include "StatusPage.hpp"

#include "bazarish/ConfigFile.hpp"
#include "bazarish/HttpServer.hpp"
#include "bazarish/I2pAddress.hpp"
#include "bazarish/Log.hpp"
#include "bazarish/WebAssets.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <string>
#include <thread>

namespace {

namespace fs = std::filesystem;
using namespace bazarish;
using namespace bazarish::registry;

constexpr char kDefaultListenHost[] = "127.0.0.1";
constexpr int kDefaultListenPort = 8460;
constexpr char kDefaultProxyHost[] = "127.0.0.1";
// i2pd's HTTP proxy.
constexpr int kDefaultProxyPort = 4444;
constexpr std::int64_t kDefaultPollSeconds = 30;
constexpr std::int64_t kMinPollSeconds = 5;
constexpr char kDefaultStateDir[] = "/var/lib/bazarish-alias-relay";
constexpr char kDefaultWebDir[] = "/usr/share/bazarish-alias-relay/web";
constexpr std::chrono::milliseconds kSignalPoll{200};
constexpr int kUsageError = 2;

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

}  // namespace

int main(int argc, char** argv)
try {
    if (argc != 3 || std::string(argv[1]) != "--config") {
        std::fprintf(stderr, "usage: %s --config <file>\n", argv[0]);
        return kUsageError;
    }
    const ConfigView config(readJsonFile(argv[2]));
    log::setComponent("alias-relay");
    if (const std::string level = config.text("logLevel"); !level.empty()) {
        const std::optional<log::Level> parsed = log::levelFromString(level);
        if (!parsed.has_value()) {
            std::fprintf(stderr, "config: logLevel is not a level\n");
            return kUsageError;
        }
        log::setLevel(*parsed);
    }
    const ConfigView::Endpoint listen
        = config.endpoint("listen").value_or(ConfigView::Endpoint{kDefaultListenHost, kDefaultListenPort});
    const ConfigView::Endpoint proxy
        = config.endpoint("proxy").value_or(ConfigView::Endpoint{kDefaultProxyHost, kDefaultProxyPort});
    const std::int64_t pollSeconds = config.number("pollSeconds", kDefaultPollSeconds);
    if (pollSeconds < kMinPollSeconds) {
        std::fprintf(stderr, "config: pollSeconds is at least %lld\n", static_cast<long long>(kMinPollSeconds));
        return kUsageError;
    }
    const std::string masterAddress = config.text("masterAddress", kMasterAddress);
    if (!isB32I2pHost(masterAddress)) {
        std::fprintf(stderr, "config: masterAddress is a .b32.i2p host\n");
        return kUsageError;
    }
    const fs::path stateDir(config.text("stateDir", kDefaultStateDir));
    const fs::path webDir(config.text("webDir", kDefaultWebDir));
    fs::create_directories(stateDir);

    Registry registry(stateDir / "registry.db", builtInRoot());
    const Identity relayKey = loadOrMakeRelayKey(stateDir / "relay.key");
    RequestStats stats;
    const std::chrono::seconds period(pollSeconds);
    Mirror mirror(registry, MasterLink{proxy.host, proxy.port, masterAddress}, period, unixNow);
    WebAssets assets(webDir);

    http::Server::Options options;
    options.host = listen.host;
    options.port = listen.port;
    http::Server server(options);
    ReadApi api(registry, stats, unixNow,
        [&registry, &mirror, &relayKey]() -> std::optional<Bytes> {
            return signView(relayKey, registry.head(), mirror.status(), unixNow());
        });
    api.mount(server);
    StatusPage page(assets, registry, mirror, stats, period, unixNow);
    page.mount(server);

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    const int port = server.start();
    log::info("relay: serving on {}:{}, head {}, master {}", listen.host, port, registry.head().seq, masterAddress);
    mirror.start();
    while (!gStop) {
        std::this_thread::sleep_for(kSignalPoll);
    }
    mirror.stop();
    server.stop();
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "alias-relay: %s\n", error.what());
    return 1;
}
