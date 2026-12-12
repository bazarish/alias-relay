// Bazarish project (c) 2026
#pragma once

#include "Registry.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace bazarish::registry {

struct MasterAnswer {
    int status = 0;
    std::string body;
    std::string error;
};

// One GET of the master's API: the target is its path and query.
using MasterFetch = std::function<MasterAnswer(const std::string& target)>;

struct MirrorStatus {
    std::optional<std::uint64_t> lastContact;
    std::optional<std::uint64_t> lastApplied;
    std::optional<std::uint64_t> stuckAtSeq;
    std::string stuckReason;
    std::string lastError;
};

class Mirror {
public:
    using Clock = std::function<std::uint64_t()>;

    Mirror(Registry& registry, MasterFetch master, std::chrono::seconds period, Clock clock);
    ~Mirror();
    Mirror(const Mirror&) = delete;
    Mirror& operator=(const Mirror&) = delete;

    void start();
    void stop();
    void pollOnce();
    MirrorStatus status() const;

private:
    void run(const std::stop_token& stop);

    Registry& registry_;
    MasterFetch master_;
    std::chrono::seconds period_;
    Clock clock_;
    mutable std::mutex mutex_;
    std::condition_variable_any wake_;
    MirrorStatus status_;
    std::jthread thread_;
};

}  // namespace bazarish::registry
