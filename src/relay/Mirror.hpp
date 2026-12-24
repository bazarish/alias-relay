// Bazarish project (c) 2026
#pragma once

#include "ReadApi.hpp"
#include "Registry.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace bazarish::registry {

struct MasterAnswer {
    int status = 0;
    std::string body;
    std::string error;
};

using MasterFetch = std::function<MasterAnswer(const std::string& target)>;

struct MirrorSource {
    std::string name;
    bool master = false;
    MasterFetch fetch;
};

// A relay with a link of its own leans on the shared list after this long without the master on it.
inline constexpr std::uint64_t kSharedAfterSeconds = 3600;

struct MirrorStatus {
    std::optional<std::uint64_t> lastContact;
    std::optional<std::uint64_t> lastApplied;
    std::optional<std::uint64_t> stuckAtSeq;
    std::string stuckReason;
    std::string lastError;
    // Nodes of the shared list, the master aside, that answered the last round that asked them.
    std::optional<std::size_t> peersAnswering;
    std::size_t peersKnown = 0;
    std::string lastSource;
};

class Mirror {
public:
    using Clock = std::function<std::uint64_t()>;

    // Without a link of its own the relay follows the shared list: the master's public address and the other relays.
    // node goes into every request, so a node of the list that is this relay itself refuses it.
    Mirror(Registry& registry, std::optional<MirrorSource> link, std::vector<MirrorSource> shared,
        std::chrono::seconds period, Clock clock, std::string node = {});
    ~Mirror();
    Mirror(const Mirror&) = delete;
    Mirror& operator=(const Mirror&) = delete;

    void start();
    void stop();
    void pollOnce();
    MirrorStatus status() const;

private:
    void run(const std::stop_token& stop);
    bool pollFrom(const MirrorSource& source, std::uint64_t now);
    void pollShared(std::uint64_t now);
    void noteMasterAnswer(const std::string& name, std::uint64_t now);
    void noteMasterSilence(const std::string& name);
    void noteError(const std::string& error);
    std::string target(const std::string& path) const;

    Registry& registry_;
    const std::optional<MirrorSource> link_;
    const std::vector<MirrorSource> shared_;
    const std::string node_;
    std::vector<bool> self_;
    std::uint64_t linkContact_ = 0;
    std::string connectedMaster_;
    std::size_t round_ = 0;
    std::chrono::seconds period_;
    Clock clock_;
    mutable std::mutex mutex_;
    std::condition_variable_any wake_;
    MirrorStatus status_;
    std::jthread thread_;
};

}  // namespace bazarish::registry
