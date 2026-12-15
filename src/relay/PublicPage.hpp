// Bazarish project (c) 2026
#pragma once

#include "Messages.hpp"
#include "Mirror.hpp"
#include "Registry.hpp"
#include "StatusPage.hpp"

#include "bazarish/HttpServer.hpp"
#include "bazarish/WebAssets.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace bazarish::registry {

class PublicPage {
public:
    using Clock = std::function<std::uint64_t()>;

    PublicPage(const std::filesystem::path& directory, Registry& registry, const Mirror& mirror,
        std::chrono::seconds period, Clock clock);
    void mount(http::Server& server);
    std::string render(const std::string& lang);
    std::string languageOf(const http::Request& request) const;

private:
    std::string languageItems(const std::string& lang) const;
    std::string contactText(const MirrorStatus& status, std::uint64_t now, const std::string& lang) const;
    std::string masterText(const RelayHealth& health, const MirrorStatus& status, const std::string& lang) const;

    WebAssets assets_;
    const Messages messages_;
    Registry& registry_;
    const Mirror& mirror_;
    std::chrono::seconds period_;
    Clock clock_;
};

}  // namespace bazarish::registry
