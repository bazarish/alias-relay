// Bazarish project (c) 2026
#pragma once

#include "Mirror.hpp"
#include "Registry.hpp"
#include "RequestStats.hpp"

#include "bazarish/HttpServer.hpp"
#include "bazarish/LoginChallenge.hpp"
#include "bazarish/PortalSession.hpp"
#include "bazarish/WebAssets.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

#include <nlohmann/json.hpp>

namespace bazarish::registry {

struct RelayHealth {
    bool chainOk = false;
    bool masterOk = false;
};

// The master counts as in touch while it answered within this many rounds.
inline constexpr std::uint64_t kSilentRounds = 3;

std::string peersText(const MirrorStatus& status);
RelayHealth healthOf(const MirrorStatus& status, std::uint64_t now, std::chrono::seconds period);
nlohmann::json relayStatus(const MirrorStatus& status, std::uint64_t now, std::chrono::seconds period);

struct RelayFacts {
    std::string admin;
    std::string address;
    std::string master;
    std::filesystem::path stateDir;
    std::function<bool()> routerReady;
};

struct MemoryUse {
    std::uint64_t residentBytes = 0;
    std::uint64_t peakBytes = 0;
    std::uint64_t totalBytes = 0;
};

struct DiskUse {
    std::uint64_t stateBytes = 0;
    std::uint64_t freeBytes = 0;
    std::uint64_t totalBytes = 0;
};

MemoryUse memoryUse();
DiskUse diskUse(const std::filesystem::path& stateDir);

class StatusPage {
public:
    using Clock = std::function<std::uint64_t()>;

    StatusPage(WebAssets& assets, Registry& registry, const Mirror& mirror, RequestStats& stats,
        std::chrono::seconds period, Clock clock, RelayFacts facts);
    void mount(http::Server& server);
    std::string render();
    std::string renderLog(const std::string& before);
    std::string renderSignIn(const std::string& error);

private:
    bool signedIn(const http::Request& request) const;
    std::int64_t now() const;

    WebAssets& assets_;
    Registry& registry_;
    const Mirror& mirror_;
    RequestStats& stats_;
    std::chrono::seconds period_;
    Clock clock_;
    RelayFacts facts_;
    std::uint64_t since_;
    service::LoginChallenge login_;
    service::PortalSession session_;
};

std::string utcText(std::uint64_t unixSeconds);

inline constexpr std::uint64_t kLogPageEntries = 50;

}  // namespace bazarish::registry
