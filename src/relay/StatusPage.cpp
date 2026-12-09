// Bazarish project (c) 2026
#include "StatusPage.hpp"

#include "bazarish/Bytes.hpp"
#include "bazarish/RegistryTypes.hpp"

#include <charconv>
#include <ctime>
#include <map>
#include <type_traits>

namespace bazarish::registry {

namespace {

constexpr std::size_t kTimeTextBytes = 32;
constexpr char kTimeFormat[] = "%Y-%m-%d %H:%M:%S UTC";

const char* const kAssets[] = {"style.css", "logo.svg", "favicon.svg", "RobotoMono-Regular.woff2",
    "RobotoMono-Bold.woff2"};

constexpr std::size_t kShownIdBytes = 8;

std::string ago(const std::optional<std::uint64_t>& at)
{
    return at.has_value() ? utcText(*at) : std::string("never");
}

std::string shortId(const Bytes& id)
{
    return toHex(Bytes(id.begin(), id.begin() + static_cast<std::ptrdiff_t>(std::min(id.size(), kShownIdBytes))));
}

struct EntryView {
    std::string kind;
    std::string subject;
    std::string detail;
};

EntryView viewOf(const Entry& entry)
{
    return std::visit(
        [](const auto& body) -> EntryView {
            using Body = std::decay_t<decltype(body)>;
            if constexpr (std::is_same_v<Body, Grant>) {
                return {"grant", shortId(body.slot.id), "until " + utcText(body.expiresAt)};
            } else if constexpr (std::is_same_v<Body, Renew>) {
                return {"renew", shortId(body.slot.id), "until " + utcText(body.expiresAt)};
            } else if constexpr (std::is_same_v<Body, Transfer>) {
                return {"transfer", shortId(body.slot.id), std::string()};
            } else if constexpr (std::is_same_v<Body, DenomKey>) {
                const DenomKeyBody key = decodeDenomKeyBody(body.doc.body);
                return {"token key", shortId(key.keyId), std::to_string(key.valueUsd) + " USD"};
            } else if constexpr (std::is_same_v<Body, DenomStop>) {
                return {"token key stopped", shortId(decodeDenomStopBody(body.doc.body)), std::string()};
            } else {
                return {"rules", "version " + std::to_string(decodeRulesBody(body.doc.body).version), std::string()};
            }
        },
        entry.body);
}

std::uint64_t pageEnd(const std::string& before, const std::uint64_t logSize)
{
    std::uint64_t end = logSize;
    if (!before.empty()) {
        const auto [last, error] = std::from_chars(before.data(), before.data() + before.size(), end);
        if (error != std::errc() || last != before.data() + before.size()) {
            end = logSize;
        }
    }
    return std::min(end, logSize);
}

}  // namespace

std::string utcText(const std::uint64_t unixSeconds)
{
    const std::time_t time = static_cast<std::time_t>(unixSeconds);
    std::tm parts{};
    if (gmtime_r(&time, &parts) == nullptr) {
        return std::to_string(unixSeconds);
    }
    char text[kTimeTextBytes] = {};
    if (std::strftime(text, sizeof(text), kTimeFormat, &parts) == 0) {
        return std::to_string(unixSeconds);
    }
    return text;
}

RelayHealth healthOf(const MirrorStatus& status, const std::uint64_t now, const std::chrono::seconds period)
{
    const std::uint64_t silence = kSilentRounds * static_cast<std::uint64_t>(period.count());
    return RelayHealth{!status.stuckAtSeq.has_value(),
        status.lastContact.has_value() && *status.lastContact + silence >= now};
}

StatusPage::StatusPage(WebAssets& assets, Registry& registry, const Mirror& mirror, RequestStats& stats,
    const std::chrono::seconds period, Clock clock)
    : assets_(assets), registry_(registry), mirror_(mirror), stats_(stats), period_(period),
      clock_(std::move(clock)), since_(clock_())
{
}

void StatusPage::mount(http::Server& server)
{
    server.get("/", [this](const http::Request&) {
        http::Response response;
        response.contentType = "text/html; charset=utf-8";
        response.headers["Cache-Control"] = "no-store";
        response.body = render();
        return response;
    });
    server.get("/log", [this](const http::Request& request) {
        http::Response response;
        response.contentType = "text/html; charset=utf-8";
        response.headers["Cache-Control"] = "no-store";
        response.body = renderLog(request.query("before"));
        return response;
    });
    for (const char* const name : kAssets) {
        server.get(std::string("/") + name,
            [this, name](const http::Request& request) { return serveWebAsset(assets_.file(name), request); });
    }
}

std::string StatusPage::render()
{
    const std::uint64_t now = clock_();
    const MirrorStatus status = mirror_.status();
    const RelayHealth health = healthOf(status, now, period_);
    const Head head = registry_.head();

    std::string verdict = "Everything is in order";
    std::string verdictClass = "ok";
    if (!health.chainOk) {
        verdict = "Stopped: the master's latest head does not check out";
        verdictClass = "err";
    } else if (!health.masterOk) {
        verdict = "The master is silent; the last checked state is served";
        verdictClass = "warn";
    }

    std::string requests;
    for (const auto& [kind, count] : stats_.counts(now)) {
        requests += "          <tr><td>" + htmlEscape(kind) + "</td><td>" + std::to_string(count.lastHour)
            + "</td><td>" + std::to_string(count.total) + "</td></tr>\n";
    }
    if (requests.empty()) {
        requests = "          <tr><td>none yet</td><td>0</td><td>0</td></tr>\n";
    }

    const std::map<std::string, std::string> values = {
        {"verdict", verdict},
        {"verdictClass", verdictClass},
        {"chain", health.chainOk ? "converges, every head checked" : htmlEscape(status.stuckReason)},
        {"chainClass", health.chainOk ? "ok" : "err"},
        {"master", (health.masterOk ? "in touch, last answer " : "silent, last answer ") + ago(status.lastContact)
            + (status.lastError.empty() ? std::string() : " (" + htmlEscape(status.lastError) + ")")},
        {"masterClass", health.masterOk ? "ok" : "warn"},
        {"headSeq", std::to_string(head.seq)},
        {"headTime", head.seq == 0 ? std::string("none yet") : utcText(head.time)},
        {"logSize", std::to_string(head.logSize)},
        {"names", std::to_string(registry_.activeSlotCount(now))},
        {"cells", std::to_string(registry_.cellCount())},
        {"requests", requests},
        {"since", utcText(since_)},
    };
    return assets_.render("status.html", values);
}

std::string StatusPage::renderLog(const std::string& before)
{
    const std::uint64_t end = pageEnd(before, registry_.head().logSize);
    const std::uint64_t from = end > kLogPageEntries ? end - kLogPageEntries : 0;
    const std::vector<Bytes> encoded = registry_.entries(from, end - from);
    std::string rows;
    for (std::size_t back = encoded.size(); back > 0; --back) {
        const Entry entry = decodeEntry(encoded[back - 1]);
        const EntryView view = viewOf(entry);
        rows += "          <tr><td>" + std::to_string(from + back - 1) + "</td><td>" + utcText(entry.at) + "</td><td>"
            + htmlEscape(view.kind) + "</td><td>" + htmlEscape(view.subject) + "</td><td>"
            + htmlEscape(view.detail) + "</td></tr>\n";
    }
    if (rows.empty()) {
        rows = "          <tr><td colspan=\"5\">empty</td></tr>\n";
    }
    const std::map<std::string, std::string> values = {
        {"rows", rows},
        {"older", from == 0 ? std::string() : "<a href=\"/log?before=" + std::to_string(from) + "\">Older</a>"},
        {"logSize", std::to_string(registry_.head().logSize)},
    };
    return assets_.render("log.html", values);
}

}  // namespace bazarish::registry
