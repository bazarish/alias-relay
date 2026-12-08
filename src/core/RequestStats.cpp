// Bazarish project (c) 2026
#include "RequestStats.hpp"

namespace bazarish::registry {

void RequestStats::note(const std::string& kind, const std::uint64_t now)
{
    const std::lock_guard lock(mutex_);
    Series& series = series_[kind];
    const std::uint64_t minute = now / kMinuteSeconds;
    const std::size_t slot = minute % kMinutes;
    if (series.minuteOf[slot] != minute) {
        series.minuteOf[slot] = minute;
        series.perMinute[slot] = 0;
    }
    ++series.perMinute[slot];
    ++series.total;
}

std::map<std::string, RequestStats::Count> RequestStats::counts(const std::uint64_t now) const
{
    const std::lock_guard lock(mutex_);
    const std::uint64_t minute = now / kMinuteSeconds;
    std::map<std::string, Count> out;
    for (const auto& [kind, series] : series_) {
        Count count{series.total, 0};
        for (std::size_t i = 0; i < kMinutes; ++i) {
            if (series.minuteOf[i] + kMinutes > minute) {
                count.lastHour += series.perMinute[i];
            }
        }
        out[kind] = count;
    }
    return out;
}

}  // namespace bazarish::registry
