// Bazarish project (c) 2026
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>

namespace bazarish::registry {

class RequestStats {
public:
    static constexpr std::size_t kMinutes = 60;
    static constexpr std::uint64_t kMinuteSeconds = 60;

    struct Count {
        std::uint64_t total = 0;
        std::uint64_t lastHour = 0;
    };

    void note(const std::string& kind, std::uint64_t now);
    std::map<std::string, Count> counts(std::uint64_t now) const;

private:
    struct Series {
        std::uint64_t total = 0;
        std::array<std::uint64_t, kMinutes> minuteOf{};
        std::array<std::uint64_t, kMinutes> perMinute{};
    };

    mutable std::mutex mutex_;
    std::map<std::string, Series> series_;
};

}  // namespace bazarish::registry
