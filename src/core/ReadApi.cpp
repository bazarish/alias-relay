// Bazarish project (c) 2026
#include "ReadApi.hpp"
#include "bazarish/RegistryCodec.hpp"

#include "bazarish/RegistryCbor.hpp"

#include <charconv>
#include <stdexcept>
#include <utility>

namespace bazarish::registry {

namespace {

constexpr int kOk = 200;
constexpr int kNoContent = 204;
constexpr int kBadRequest = 400;
constexpr int kNotFound = 404;
constexpr int kConflict = 409;
constexpr int kUnavailable = 503;
constexpr char kPrefix[] = "/api/";

std::uint64_t numberParam(const http::Request& request, const std::string& name)
{
    const std::string text = request.query(name);
    std::uint64_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || error != std::errc() || end != text.data() + text.size()) {
        throw std::invalid_argument("query " + name + " is not a number");
    }
    return value;
}

Bytes idParam(const std::string& hex)
{
    const Bytes id = fromHex(hex);
    if (id.size() != kSparseKeyBytes) {
        throw std::invalid_argument("an id is 32 bytes of hex");
    }
    return id;
}

http::Response cbor(const Bytes& body)
{
    http::Response response;
    response.status = kOk;
    response.contentType = kCborType;
    response.body.assign(body.begin(), body.end());
    return response;
}

http::Response plain(const int status, const std::string& text)
{
    http::Response response;
    response.status = status;
    response.contentType = "text/plain; charset=utf-8";
    response.body = text;
    return response;
}

nlohmann::json hashList(const std::vector<Bytes>& hashes)
{
    nlohmann::json out = nlohmann::json::array();
    for (const Bytes& hash : hashes) {
        out.push_back(binary(hash));
    }
    return out;
}

}  // namespace

nlohmann::json proofJson(const SparseProof& proof)
{
    return {{"empty", binary(proof.empty)}, {"siblings", hashList(proof.siblings)}};
}

SparseProof proofFromJson(const nlohmann::json& value)
{
    requireMap(value, {"empty", "siblings"});
    SparseProof proof{binaryOf(value, "empty", kSparseKeyBytes), {}};
    const nlohmann::json& siblings = value.at("siblings");
    if (!siblings.is_array() || siblings.size() > kSparseDepth) {
        throw std::invalid_argument("registry: a proof has at most one sibling a level");
    }
    for (const nlohmann::json& sibling : siblings) {
        if (!sibling.is_binary() || sibling.get_binary().size() != kDigestBytes) {
            throw std::invalid_argument("registry: a sibling is a hash");
        }
        proof.siblings.emplace_back(sibling.get_binary().begin(), sibling.get_binary().end());
    }
    return proof;
}

ReadApi::ReadApi(Registry& registry, RequestStats& stats, Clock clock, View view)
    : registry_(registry), stats_(stats), clock_(std::move(clock)), view_(std::move(view))
{
}

void ReadApi::mount(http::Server& server)
{
    server.get("/api/{segment}", [this](const http::Request& request) { return answer(request); });
    server.get("/api/{segment}/{segment}", [this](const http::Request& request) { return answer(request); });
    server.get("/api/{segment}/{segment}/{segment}", [this](const http::Request& request) { return answer(request); });
}

http::Response ReadApi::answer(const http::Request& request)
{
    std::string kind = "unknown";
    http::Response response;
    try {
        response = route(request, kind);
    } catch (const Refused& refusal) {
        response = plain(kConflict, refusal.what());
    } catch (const std::invalid_argument& bad) {
        response = plain(kBadRequest, bad.what());
    } catch (const nlohmann::json::exception& bad) {
        response = plain(kBadRequest, bad.what());
    }
    stats_.note(kind, clock_());
    return response;
}

http::Response ReadApi::route(const http::Request& request, std::string& kind)
{
    if (request.path.rfind(kPrefix, 0) != 0) {
        return plain(kNotFound, "not here");
    }
    const std::string rest = request.path.substr(sizeof(kPrefix) - 1);
    const std::size_t slash = rest.find('/');
    kind = rest.substr(0, slash);
    const std::string tail = slash == std::string::npos ? std::string() : rest.substr(slash + 1);

    if (kind == "head" && tail.empty()) {
        const std::optional<SignedHead> head = registry_.signedHead();
        if (!head.has_value()) {
            return plain(kUnavailable, "no head yet");
        }
        return cbor(encodeSignedHead(*head));
    }
    if (kind == "log" && tail.empty()) {
        const std::uint64_t count = numberParam(request, "count");
        if (count == 0 || count > kPageEntries) {
            throw std::invalid_argument("count is 1 to " + std::to_string(kPageEntries));
        }
        nlohmann::json entries = nlohmann::json::array();
        for (const Bytes& entry : registry_.entries(numberParam(request, "from"), count)) {
            entries.push_back(binary(entry));
        }
        return cbor(canonicalCbor(entries));
    }
    if (kind == "consistency" && tail.empty()) {
        return cbor(canonicalCbor(
            hashList(registry_.consistency(numberParam(request, "from"), numberParam(request, "to")))));
    }
    if (kind == "inclusion" && tail.empty()) {
        return cbor(canonicalCbor(
            hashList(registry_.inclusion(numberParam(request, "index"), numberParam(request, "size")))));
    }
    if (kind == "slot") {
        const Bytes slot = idParam(tail.substr(tail.find('/') == std::string::npos ? 0 : tail.find('/') + 1));
        const std::optional<SignedHead> head = registry_.signedHead();
        if (!head.has_value()) {
            return plain(kUnavailable, "no head yet");
        }
        nlohmann::json answer = {{"head", binary(encodeSignedHead(*head))}, {"proof", proofJson(registry_.slotProof(slot))}};
        if (const std::optional<Bytes> leaf = registry_.leafBytes(slot); leaf.has_value()) {
            answer["leaf"] = binary(*leaf);
        }
        return cbor(canonicalCbor(answer));
    }
    if (kind == "cell") {
        const Bytes cell = idParam(tail);
        const std::optional<SignedHead> head = registry_.signedHead();
        if (!head.has_value()) {
            return plain(kUnavailable, "no head yet");
        }
        nlohmann::json answer = {{"head", binary(encodeSignedHead(*head))}, {"proof", proofJson(registry_.cellProof(cell))}};
        if (const std::optional<Bytes> body = registry_.cellBytes(cell); body.has_value()) {
            answer["cell"] = binary(*body);
        }
        return cbor(canonicalCbor(answer));
    }
    if (kind == "update" && tail.empty()) {
        const std::uint64_t since = numberParam(request, "since");
        if (since == registry_.head().seq) {
            return plain(kNoContent, "");
        }
        const std::optional<Update> update = registry_.updateSince(since);
        if (!update.has_value()) {
            return plain(kConflict, "that head is not one of this node's");
        }
        return cbor(encodeUpdate(*update));
    }
    if (kind == "view" && tail.empty() && view_) {
        const std::optional<Bytes> view = view_();
        if (!view.has_value()) {
            return plain(kUnavailable, "no view yet");
        }
        return cbor(*view);
    }
    kind = "unknown";
    return plain(kNotFound, "not here");
}

}  // namespace bazarish::registry
