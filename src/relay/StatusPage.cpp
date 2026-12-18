// Bazarish project (c) 2026
#include "StatusPage.hpp"

#include "bazarish/Bytes.hpp"
#include "bazarish/Log.hpp"
#include "bazarish/RegistryTypes.hpp"

#include <unistd.h>

#include <charconv>
#include <ctime>
#include <fstream>
#include <map>
#include <sstream>
#include <type_traits>

namespace bazarish::registry {

namespace {

constexpr std::size_t kTimeTextBytes = 32;
constexpr char kTimeFormat[] = "%Y-%m-%d %H:%M:%S UTC";

const char* const kAssets[] = {"style.css", "logo.svg", "favicon.svg", "RobotoMono-Regular.woff2",
    "RobotoMono-Bold.woff2", "copy.js", "signin.js"};

using http::filled;

constexpr char kSessionCookie[] = "relay-admin";
constexpr char kConsumerName[] = "bazarish alias relay";
constexpr char kConsumerPlace[] = "alias registry relay";
constexpr char kConsumerRole[] = "admin";
constexpr std::size_t kSecretBytes = 32;
constexpr std::int64_t kSessionSeconds = 12 * 60 * 60;
constexpr int kSeeOther = 303;
constexpr int kUnauthorized = 401;
constexpr int kForbidden = 403;
constexpr std::uint64_t kKibibyte = 1024;
constexpr std::uint64_t kMebibyte = kKibibyte * kKibibyte;
constexpr char kResidentField[] = "VmRSS:";
constexpr char kPeakField[] = "VmHWM:";

void sendHtml(http::Response& response, const std::string& body, const int status = http::Response{}.status)
{
    response.status = status;
    response.contentType = "text/html; charset=utf-8";
    response.headers["Cache-Control"] = "no-store";
    response.body = body;
}

void redirectTo(http::Response& response, const std::string& where)
{
    response.status = kSeeOther;
    response.headers["Location"] = where;
}

std::string notice(const std::string& text)
{
    return "    <p class=\"notice is-error\">" + htmlEscape(text) + "</p>\n";
}

std::string mib(const std::uint64_t bytes)
{
    return std::to_string(bytes / kMebibyte) + " MiB";
}

std::uint64_t statusKibibytes(const std::string& text, const std::string& field)
{
    const std::size_t at = text.find("\n" + field);
    if (at == std::string::npos) {
        throw std::runtime_error("/proc/self/status has no " + field);
    }
    std::istringstream line(text.substr(at + 1 + field.size()));
    std::uint64_t value = 0;
    if (!(line >> value)) {
        throw std::runtime_error("/proc/self/status: " + field + " is not a number");
    }
    return value;
}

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

MemoryUse memoryUse()
{
    std::ifstream in("/proc/self/status");
    std::stringstream text;
    text << "\n" << in.rdbuf();
    if (!in.good() && !in.eof()) {
        throw std::runtime_error("cannot read /proc/self/status");
    }
    const long pages = ::sysconf(_SC_PHYS_PAGES);
    const long pageBytes = ::sysconf(_SC_PAGE_SIZE);
    if (pages <= 0 || pageBytes <= 0) {
        throw std::runtime_error("the host does not say how much memory it has");
    }
    return MemoryUse{statusKibibytes(text.str(), kResidentField) * kKibibyte,
        statusKibibytes(text.str(), kPeakField) * kKibibyte,
        static_cast<std::uint64_t>(pages) * static_cast<std::uint64_t>(pageBytes)};
}

DiskUse diskUse(const std::filesystem::path& stateDir)
{
    std::uint64_t held = 0;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(stateDir)) {
        if (entry.is_regular_file() && !entry.is_symlink()) {
            held += entry.file_size();
        }
    }
    const std::filesystem::space_info space = std::filesystem::space(stateDir);
    return DiskUse{held, space.available, space.capacity};
}

std::string peersText(const MirrorStatus& status)
{
    if (!status.peersAnswering.has_value()) {
        return "the shared list is not asked yet";
    }
    if (*status.peersAnswering == 0) {
        return "no other node answers either";
    }
    return "in touch with " + std::to_string(*status.peersAnswering) + " of " + std::to_string(status.peersKnown)
        + " nodes of the shared list";
}

RelayHealth healthOf(const MirrorStatus& status, const std::uint64_t now, const std::chrono::seconds period)
{
    const std::uint64_t silence = kSilentRounds * static_cast<std::uint64_t>(period.count());
    return RelayHealth{!status.stuckAtSeq.has_value(),
        status.lastContact.has_value() && *status.lastContact + silence >= now};
}

nlohmann::json relayStatus(const MirrorStatus& status, const std::uint64_t now, const std::chrono::seconds period)
{
    const RelayHealth health = healthOf(status, now, period);
    nlohmann::json out = {{"role", "relay"}, {"master", {{"ok", health.masterOk}}}, {"chain", {{"ok", health.chainOk}}},
        {"peers", {{"known", status.peersKnown}}}};
    if (status.lastContact.has_value()) {
        out["master"]["contact"] = *status.lastContact;
    }
    if (status.lastApplied.has_value()) {
        out["master"]["applied"] = *status.lastApplied;
    }
    if (status.stuckAtSeq.has_value()) {
        out["chain"]["stuckAt"] = *status.stuckAtSeq;
        out["chain"]["reason"] = status.stuckReason;
    }
    if (status.peersAnswering.has_value()) {
        out["peers"]["answering"] = *status.peersAnswering;
    }
    return out;
}

StatusPage::StatusPage(WebAssets& assets, Registry& registry, const Mirror& mirror, RequestStats& stats,
    const std::chrono::seconds period, Clock clock, RelayFacts facts)
    : assets_(assets), registry_(registry), mirror_(mirror), stats_(stats), period_(period),
      clock_(std::move(clock)), facts_(std::move(facts)), since_(clock_()),
      login_(toHex(randomBytes(kSecretBytes)), service::LoginConsumer{kConsumerName, {kConsumerPlace}, kConsumerRole}),
      session_(toHex(randomBytes(kSecretBytes)), kSessionSeconds)
{
}

std::int64_t StatusPage::now() const
{
    return static_cast<std::int64_t>(clock_());
}

bool StatusPage::signedIn(const http::Request& request) const
{
    try {
        return session_.verify(request.cookie(kSessionCookie), now()) == facts_.admin;
    } catch (const std::exception&) {
        return false;
    }
}

std::string StatusPage::renderSignIn(const std::string& error)
{
    return assets_.render("signin.html",
        {{"challenge", htmlEscape(login_.issue(now()))}, {"error", error.empty() ? std::string() : notice(error)}});
}

void StatusPage::mount(http::Server& server)
{
    const auto gated = [this](auto render) {
        return filled([this, render](const http::Request& request, http::Response& response) {
            if (!signedIn(request)) {
                redirectTo(response, "/login");
                return;
            }
            sendHtml(response, render(request));
        });
    };
    server.get("/", gated([this](const http::Request&) { return render(); }));
    server.get("/log", gated([this](const http::Request& request) { return renderLog(request.query("before")); }));
    server.get("/login", filled([this](const http::Request& request, http::Response& response) {
        if (signedIn(request)) {
            redirectTo(response, "/");
            return;
        }
        sendHtml(response, renderSignIn({}));
    }));
    server.post("/login", filled([this](const http::Request& request, http::Response& response) {
        std::string who;
        try {
            who = login_.verify(request.param("challenge"), request.param("blob"), now());
        } catch (const std::exception& error) {
            log::info("admin: a sign-in refused: {}", error.what());
            sendHtml(response, renderSignIn("The signature did not verify, or the challenge has expired"), kUnauthorized);
            return;
        }
        if (who != facts_.admin) {
            log::warn("admin: {} is not the admin of this relay, refused", who);
            sendHtml(response, renderSignIn("That key is not the admin of this relay"), kForbidden);
            return;
        }
        response.headers["Set-Cookie"]
            = std::string(kSessionCookie) + "=" + session_.issue(who, now()) + "; HttpOnly; SameSite=Strict; Path=/";
        redirectTo(response, "/");
    }));
    server.post("/logout", filled([this](const http::Request& request, http::Response& response) {
        session_.revoke(request.cookie(kSessionCookie), now());
        response.headers["Set-Cookie"] = std::string(kSessionCookie) + "=; HttpOnly; SameSite=Strict; Path=/; Max-Age=0";
        redirectTo(response, "/login");
    }));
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
    const MemoryUse memory = memoryUse();
    const DiskUse disk = diskUse(facts_.stateDir);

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
            + (health.masterOk ? std::string() : "; " + peersText(status))
            + (status.lastError.empty() ? std::string() : " (" + htmlEscape(status.lastError) + ")")},
        {"masterClass", health.masterOk ? "ok" : "warn"},
        {"headSeq", std::to_string(head.seq)},
        {"headTime", head.seq == 0 ? std::string("none yet") : utcText(head.time)},
        {"logSize", std::to_string(head.logSize)},
        {"names", std::to_string(registry_.activeSlotCount(now))},
        {"cells", std::to_string(registry_.cellCount())},
        {"requests", requests},
        {"since", utcText(since_)},
        {"address", htmlEscape(facts_.address)},
        {"masterAddress", htmlEscape(facts_.master)},
        {"router", facts_.routerReady() ? "ready" : "building tunnels"},
        {"routerClass", facts_.routerReady() ? "ok" : "warn"},
        {"lastApplied", ago(status.lastApplied) + (status.lastSource.empty() ? std::string() : " from " + htmlEscape(status.lastSource))},
        {"memory", mib(memory.residentBytes) + " now, " + mib(memory.peakBytes) + " at most, of " + mib(memory.totalBytes)},
        {"disk", mib(disk.stateBytes) + " held, " + mib(disk.freeBytes) + " free of " + mib(disk.totalBytes)},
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
