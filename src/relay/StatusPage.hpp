// Bazarish project (c) 2026
#pragma once

#include "Mirror.hpp"
#include "Registry.hpp"
#include "RequestStats.hpp"

#include "bazarish/HttpServer.hpp"
#include "bazarish/WebAssets.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>

namespace bazarish::registry {

struct RelayHealth {
    bool chainOk = false;
    bool masterOk = false;
};

// The master counts as in touch while it answered within this many rounds.
inline constexpr std::uint64_t kSilentRounds = 3;

RelayHealth healthOf(const MirrorStatus& status, std::uint64_t now, std::chrono::seconds period);

class StatusPage {
public:
    using Clock = std::function<std::uint64_t()>;

    StatusPage(WebAssets& assets, Registry& registry, const Mirror& mirror, RequestStats& stats,
        std::chrono::seconds period, Clock clock);
    void mount(http::Server& server);
    std::string render();
    std::string renderLog(const std::string& before);

private:
    WebAssets& assets_;
    Registry& registry_;
    const Mirror& mirror_;
    RequestStats& stats_;
    std::chrono::seconds period_;
    Clock clock_;
    std::uint64_t since_;
};

std::string utcText(std::uint64_t unixSeconds);

inline constexpr std::uint64_t kLogPageEntries = 50;

}  // namespace bazarish::registry
