// Bazarish project (c) 2026
#include "ReadApi.hpp"
#include "bazarish/RegistryCodec.hpp"

#include "bazarish/RegistryCbor.hpp"

#include <algorithm>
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

SlotRef slotParam(const std::string& path)
{
    const std::size_t slash = path.find('/');
    if (slash == std::string::npos) {
        throw std::invalid_argument("a slot is read as <length>/<id>");
    }
    const std::string lengthText = path.substr(0, slash);
    std::size_t length = 0;
    const auto [end, error] = std::from_chars(lengthText.data(), lengthText.data() + lengthText.size(), length);
    if (lengthText.empty() || error != std::errc() || end != lengthText.data() + lengthText.size()
        || length < kAliasMinLength || length > kAliasMaxLength) {
        throw std::invalid_argument("a slot's length is out of range");
    }
    return SlotRef{static_cast<std::uint8_t>(length), idParam(path.substr(slash + 1))};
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


ReadApi::ReadApi(Registry& registry, RequestStats& stats, Clock clock, View view, std::string node, Status status)
    : registry_(registry), stats_(stats), clock_(std::move(clock)), view_(std::move(view)), node_(std::move(node)),
      status_(std::move(status)), startedAt_(clock_())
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
    if (!node_.empty() && request.query(kNodeParam) == node_) {
        return plain(kMisdirectedStatus, "the asking node is this node");
    }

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
    if (kind == "slot" || kind == "cell") {
        const ProvenItem proven
            = kind == "slot" ? registry_.provenSlot(slotParam(tail)) : registry_.provenCell(idParam(tail));
        if (!proven.head.has_value()) {
            return plain(kUnavailable, "no head yet");
        }
        nlohmann::json answer
            = {{"head", binary(encodeSignedHead(*proven.head))}, {"proof", proofJson(proven.proof)}};
        if (proven.item.has_value()) {
            answer[kind == "slot" ? "leaf" : "cell"] = binary(*proven.item);
        }
        return cbor(canonicalCbor(answer));
    }
    if (kind == "update" && tail.empty()) {
        return update(numberParam(request, "since"));
    }
    if (kind == "keys" && tail.empty()) {
        nlohmann::json keys = nlohmann::json::array();
        for (const DenomKeyState& key : registry_.denomKeys()) {
            keys.push_back({{"doc", rootDocToJson(key.doc)}, {"stopped", key.stopped}});
        }
        return cbor(canonicalCbor(keys));
    }
    if (kind == "view" && tail.empty() && view_) {
        const std::optional<Bytes> view = view_();
        if (!view.has_value()) {
            return plain(kUnavailable, "no view yet");
        }
        return cbor(*view);
    }
    if (kind == "status" && tail.empty()) {
        return status();
    }
    kind = "unknown";
    return plain(kNotFound, "not here");
}

ReadApi::Counts ReadApi::counts(const std::uint64_t headSeq, const std::uint64_t now)
{
    const std::lock_guard lock(countsMutex_);
    if (!counts_.has_value() || counts_->headSeq != headSeq || now >= counts_->at + kCountSeconds) {
        counts_ = Counts{headSeq, now, registry_.activeSlotCount(now), registry_.cellCount()};
    }
    return *counts_;
}

http::Response ReadApi::status()
{
    const std::uint64_t now = clock_();
    const Head head = registry_.head();
    const std::vector<DenomKeyState> keys = registry_.denomKeys();
    const auto issuing = std::count_if(keys.begin(), keys.end(), [now](const DenomKeyState& key) {
        return !key.stopped && key.body.issueFrom <= now && now < key.body.issueUntil;
    });
    const Counts counted = counts(head.seq, now);
    nlohmann::json answer = {{"v", kFormatVersion}, {"time", now}, {"startedAt", startedAt_},
        {"head", {{"seq", head.seq}, {"time", head.time}, {"logSize", head.logSize}}},
        {"keys", {{"known", keys.size()}, {"issuing", issuing}}},
        {"counts", {{"aliases", counted.aliases}, {"cells", counted.cells}}}};
    if (status_) {
        answer.update(status_());
    }
    return cbor(canonicalCbor(answer));
}

http::Response ReadApi::update(const std::uint64_t since)
{
    const std::uint64_t headSeq = registry_.head().seq;
    if (since == headSeq) {
        return plain(kNoContent, "");
    }
    if (since == 0) {
        std::shared_ptr<const WholeUpdate> whole;
        {
            const std::lock_guard lock(wholeMutex_);
            whole = whole_;
        }
        if (whole != nullptr && whole->headSeq == headSeq) {
            return cbor(whole->body);
        }
    }
    if (building_.fetch_add(1) >= kMaxUpdateBuilds) {
        building_.fetch_sub(1);
        return plain(kUnavailable, "busy, ask again later");
    }
    struct Building {
        std::atomic<int>& count;
        ~Building() { count.fetch_sub(1); }
    } const building{building_};

    const std::optional<Update> found = registry_.updateSince(since);
    if (!found.has_value()) {
        return plain(kConflict, "that head is not one of this node's");
    }
    const auto made = std::make_shared<const WholeUpdate>(WholeUpdate{decodeHead(found->head.head).seq, encodeUpdate(*found)});
    if (since == 0) {
        const std::lock_guard lock(wholeMutex_);
        whole_ = made;
    }
    return cbor(made->body);
}

}  // namespace bazarish::registry
