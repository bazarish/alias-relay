// Bazarish project (c) 2026
#include "PublicPage.hpp"

#include "StatusPage.hpp"

#include "bazarish/Clock.hpp"
#include "bazarish/Percent.hpp"

#include <map>
#include <stdexcept>

namespace bazarish::registry {

namespace {

constexpr char kTemplate[] = "page.html";
constexpr char kMessages[] = "messages.json";
constexpr int kSeeOther = 303;
constexpr char kLanguageCookie[] = "lang";
constexpr char kLanguageQuery[] = "lang";
constexpr char kHome[] = "/";

}  // namespace

PublicPage::PublicPage(const std::filesystem::path& directory, Registry& registry, const Mirror& mirror,
    const std::chrono::seconds period, Clock clock)
    : assets_(directory), messages_(directory / kMessages), registry_(registry), mirror_(mirror), period_(period),
      clock_(std::move(clock))
{
    for (const Language& language : messages_.languages()) {
        if (render(language.code).find("{{") != std::string::npos) {
            throw std::runtime_error("the public page leaves a placeholder unfilled in " + language.code);
        }
    }
}

std::string PublicPage::languageOf(const http::Request& request) const
{
    const std::string asked = request.query(kLanguageQuery);
    if (messages_.knows(asked)) {
        return asked;
    }
    return messages_.codeFor(request.cookie(kLanguageCookie));
}

void PublicPage::mount(http::Server& server)
{
    server.get(kHome, http::filled([this](const http::Request& request, http::Response& response) {
        response.contentType = "text/html; charset=utf-8";
        response.headers["Cache-Control"] = "no-store";
        response.body = render(languageOf(request));
    }));
    server.get("/lang/{lang}", [this](const http::Request& request) {
        http::Response answer;
        if (messages_.knows(request.captures.at(0))) {
            answer.headers["Set-Cookie"] = languageCookie(request.captures.at(0));
        }
        answer.status = kSeeOther;
        answer.headers["Location"] = sameSitePath(request.query("back"));
        return answer;
    });
    for (const std::string& name : assets_.published()) {
        server.get("/" + name,
            [this, name](const http::Request& request) { return serveWebAsset(assets_.file(name), request); });
    }
}

std::string PublicPage::languageItems(const std::string& lang) const
{
    std::string items;
    for (const Language& language : messages_.languages()) {
        const std::string link = "<a href=\"/lang/" + language.code + "?back=" + percentEncode(kHome) + "\" hreflang=\""
            + language.code + "\" lang=\"" + language.code + "\""
            + (language.code == lang ? " aria-current=\"page\"" : "") + ">" + htmlEscape(language.name) + "</a>";
        items += "<li>" + link + "</li>\n";
    }
    return items;
}

std::string PublicPage::contactText(const MirrorStatus& status, const std::uint64_t now, const std::string& lang) const
{
    if (!status.lastContact.has_value()) {
        return htmlEscape(messages_.text("contact.never", lang));
    }
    const std::uint64_t elapsed = now > *status.lastContact ? now - *status.lastContact : 0;
    const std::uint64_t days = elapsed / kSecondsPerDay;
    const std::uint64_t hours = elapsed % kSecondsPerDay / kSecondsPerHour;
    const std::uint64_t minutes = elapsed % kSecondsPerHour / kSecondsPerMinute;
    std::string span;
    if (days > 0) {
        span = messages_.text("span.days", lang, {std::to_string(days), std::to_string(hours)});
    } else if (hours > 0) {
        span = messages_.text("span.hours", lang, {std::to_string(hours), std::to_string(minutes)});
    } else if (minutes > 0) {
        span = messages_.text("span.minutes", lang, {std::to_string(minutes)});
    }
    const std::string ago = span.empty() ? messages_.text("contact.now", lang) : messages_.text("contact.ago", lang, {span});
    return "<bdi>" + htmlEscape(utcText(*status.lastContact)) + "</bdi><br>" + htmlEscape(ago);
}

std::string PublicPage::masterText(const RelayHealth& health, const MirrorStatus& status, const std::string& lang) const
{
    if (health.masterOk) {
        return "{{t.master.online}}";
    }
    if (!status.peersAnswering.has_value()) {
        return "{{t.master.silent}}";
    }
    if (*status.peersAnswering == 0) {
        return "{{t.master.silent.alone}}";
    }
    return htmlEscape(messages_.text("master.silent.peers", lang, {std::to_string(*status.peersAnswering)}));
}

std::string PublicPage::render(const std::string& lang)
{
    const std::uint64_t now = clock_();
    const MirrorStatus status = mirror_.status();
    const RelayHealth health = healthOf(status, now, period_);
    const Head head = registry_.head();

    std::string verdict = "{{t.verdict.ok}}";
    std::string verdictClass = "is-ok";
    if (!health.chainOk) {
        verdict = "{{t.verdict.stopped}}";
        verdictClass = "is-error";
    } else if (!health.masterOk) {
        verdict = "{{t.verdict.silent}}";
        verdictClass = "is-waiting";
    }

    const std::map<std::string, std::string> values = {
        {"lang", lang},
        {"dir", messages_.language(lang).rightToLeft ? "rtl" : "ltr"},
        {"languageName", htmlEscape(messages_.language(lang).name)},
        {"languageItems", languageItems(lang)},
        {"verdict", verdict},
        {"verdictClass", verdictClass},
        {"master", masterText(health, status, lang)},
        {"masterClass", health.masterOk ? "is-ok" : "is-waiting"},
        {"contact", contactText(status, now, lang)},
        {"registry", health.chainOk ? "{{t.registry.checked}}" : "{{t.registry.stopped}}"},
        {"registryClass", health.chainOk ? "is-ok" : "is-error"},
        {"updated", head.seq == 0 ? std::string("{{t.updated.never}}") : utcText(head.time)},
        {"names", std::to_string(registry_.activeSlotCount(now))},
        {"cells", std::to_string(registry_.cellCount())},
    };
    return messages_.translate(assets_.render(kTemplate, values), lang);
}

}  // namespace bazarish::registry
