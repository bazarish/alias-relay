// Bazarish project (c) 2026
#pragma once

#include "Registry.hpp"
#include "RequestStats.hpp"

#include "bazarish/HttpServer.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace bazarish::registry {

inline constexpr std::uint64_t kPageEntries = 256;
inline constexpr char kCborType[] = "application/cbor";
inline constexpr char kNodeParam[] = "node";
inline constexpr int kMisdirectedStatus = 421;
inline constexpr int kMaxUpdateBuilds = 2;
inline constexpr std::uint64_t kCountSeconds = 60;

class ReadApi {
public:
    using Clock = std::function<std::uint64_t()>;
    using View = std::function<std::optional<Bytes>()>;
    // The node's own part of /api/status: a map merged over the registry's part.
    using Status = std::function<nlohmann::json()>;

    // node is the id this node puts in its own sync requests: a request carrying it is refused.
    ReadApi(Registry& registry, RequestStats& stats, Clock clock, View view = {}, std::string node = {},
        Status status = {});
    void mount(http::Server& server);
    http::Response answer(const http::Request& request);

private:
    http::Response route(const http::Request& request, std::string& kind);
    http::Response update(std::uint64_t since);
    http::Response status();

    // Counting reads every leaf, so an answer may be up to kCountSeconds old for the same head.
    struct Counts {
        std::uint64_t headSeq = 0;
        std::uint64_t at = 0;
        std::size_t aliases = 0;
        std::size_t cells = 0;
    };
    Counts counts(std::uint64_t headSeq, std::uint64_t now);

    struct WholeUpdate {
        std::uint64_t headSeq = 0;
        Bytes body;
    };

    Registry& registry_;
    RequestStats& stats_;
    Clock clock_;
    View view_;
    const std::string node_;
    Status status_;
    const std::uint64_t startedAt_;
    std::mutex countsMutex_;
    std::optional<Counts> counts_;
    std::mutex wholeMutex_;
    std::shared_ptr<const WholeUpdate> whole_;
    std::atomic<int> building_{0};
};


}  // namespace bazarish::registry
