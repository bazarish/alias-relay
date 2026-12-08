// Bazarish project (c) 2026
#pragma once

#include "Registry.hpp"
#include "RequestStats.hpp"

#include "bazarish/HttpServer.hpp"

#include <functional>
#include <optional>
#include <string>

namespace bazarish::registry {

inline constexpr std::uint64_t kPageEntries = 256;
inline constexpr char kCborType[] = "application/cbor";

class ReadApi {
public:
    using Clock = std::function<std::uint64_t()>;
    using View = std::function<std::optional<Bytes>()>;

    ReadApi(Registry& registry, RequestStats& stats, Clock clock, View view = {});
    void mount(http::Server& server);
    http::Response answer(const http::Request& request);

private:
    http::Response route(const http::Request& request, std::string& kind);

    Registry& registry_;
    RequestStats& stats_;
    Clock clock_;
    View view_;
};

nlohmann::json proofJson(const SparseProof& proof);
SparseProof proofFromJson(const nlohmann::json& value);

}  // namespace bazarish::registry
