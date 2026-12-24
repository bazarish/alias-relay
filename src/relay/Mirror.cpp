// Bazarish project (c) 2026
#include "Mirror.hpp"

#include "bazarish/Log.hpp"
#include "bazarish/RegistryReader.hpp"
#include "bazarish/StopWake.hpp"

#include <algorithm>
#include <utility>

namespace bazarish::registry {

namespace {

constexpr int kOk = 200;
constexpr int kNoContent = 204;
constexpr int kConflict = 409;
constexpr int kUnavailable = 503;

}  // namespace

Mirror::Mirror(Registry& registry, std::optional<MirrorSource> link, std::vector<MirrorSource> shared,
    const std::chrono::seconds period, Clock clock, std::string node)
    : registry_(registry), link_(std::move(link)), shared_(std::move(shared)), node_(std::move(node)),
      self_(shared_.size(), false), period_(period), clock_(std::move(clock))
{
    status_.lastContact = registry_.masterContact();
    status_.peersKnown = static_cast<std::size_t>(
        std::count_if(shared_.begin(), shared_.end(), [](const MirrorSource& source) { return !source.master; }));
    linkContact_ = status_.lastContact.value_or(clock_());
}

Mirror::~Mirror()
{
    stop();
}

void Mirror::start()
{
    thread_ = std::jthread([this](const std::stop_token& stop) { run(stop); });
}

void Mirror::stop()
{
    if (thread_.joinable()) {
        thread_.request_stop();
        thread_.join();
    }
}

void Mirror::run(const std::stop_token& stop)
{
    const StopWake wake(stop, mutex_, wake_);
    while (!stop.stop_requested()) {
        pollOnce();
        std::unique_lock lock(mutex_);
        wake_.wait_for(lock, period_, [&stop] { return stop.stop_requested(); });
    }
}

void Mirror::pollOnce()
{
    const std::uint64_t now = clock_();
    if (link_.has_value()) {
        if (pollFrom(*link_, now)) {
            linkContact_ = now;
            const std::lock_guard lock(mutex_);
            status_.peersAnswering.reset();
            return;
        }
        if (now < linkContact_ + kSharedAfterSeconds) {
            const std::lock_guard lock(mutex_);
            status_.peersAnswering.reset();
            return;
        }
    }
    pollShared(now);
}

void Mirror::noteMasterAnswer(const std::string& name, const std::uint64_t now)
{
    registry_.noteMasterContact(now);
    {
        const std::lock_guard lock(mutex_);
        status_.lastContact = now;
    }
    if (connectedMaster_ != name) {
        connectedMaster_ = name;
        log::info("relay: connected to the master {}", name);
    }
}

void Mirror::noteMasterSilence(const std::string& name)
{
    if (connectedMaster_ == name) {
        connectedMaster_.clear();
    }
}

void Mirror::noteError(const std::string& error)
{
    const std::lock_guard lock(mutex_);
    status_.lastError = error;
    log::warn("relay: {}", error);
}

bool Mirror::pollFrom(const MirrorSource& source, const std::uint64_t now)
{
    const Head current = registry_.head();
    const MasterAnswer response = source.fetch(target("/api/update?since=" + std::to_string(current.seq)));
    if (response.status == kMisdirectedStatus) {
        noteError(source.name + " is this relay itself");
        return false;
    }
    if (!response.error.empty()
        || (response.status != kOk && response.status != kNoContent && response.status != kConflict
            && response.status != kUnavailable)) {
        noteMasterSilence(source.name);
        noteError(source.name + " is out of reach: "
            + (response.error.empty() ? "answered " + std::to_string(response.status) : response.error));
        return false;
    }
    if (source.master) {
        noteMasterAnswer(source.name, now);
    }
    {
        const std::lock_guard lock(mutex_);
        status_.lastError.clear();
    }
    if (response.status == kUnavailable) {
        noteError(source.name + " is busy");
        return true;
    }
    if (response.status == kConflict) {
        const std::string reason = source.name + " does not know this node's head " + std::to_string(current.seq);
        if (!source.master) {
            noteError(reason);
            return true;
        }
        const std::lock_guard lock(mutex_);
        status_.stuckAtSeq = current.seq;
        status_.stuckReason = reason;
        log::error("relay: stuck: {}", reason);
        return true;
    }
    if (response.status == kNoContent) {
        if (source.master) {
            const std::lock_guard lock(mutex_);
            status_.stuckAtSeq.reset();
            status_.stuckReason.clear();
        }
        return true;
    }
    try {
        const Update update = decodeUpdate(Bytes(response.body.begin(), response.body.end()));
        registry_.apply(update, now);
        const std::lock_guard lock(mutex_);
        status_.lastApplied = now;
        status_.lastSource = source.name;
        status_.stuckAtSeq.reset();
        status_.stuckReason.clear();
        log::info("relay: head {} taken in from {}", registry_.head().seq, source.name);
    } catch (const std::exception& refusal) {
        if (!source.master) {
            noteError(source.name + " sent an update that does not check out: " + refusal.what());
            return true;
        }
        const std::lock_guard lock(mutex_);
        status_.stuckAtSeq = current.seq;
        status_.stuckReason = refusal.what();
        log::error("relay: stuck at head {}: {}", current.seq, status_.stuckReason);
    }
    return true;
}

void Mirror::pollShared(const std::uint64_t now)
{
    const std::uint64_t current = registry_.head().seq;
    std::size_t answering = 0;
    const MirrorSource* best = nullptr;
    std::uint64_t bestSeq = current;
    const std::size_t count = shared_.size();
    for (std::size_t step = 0; step < count; ++step) {
        const std::size_t at = (round_ + step) % count;
        if (self_[at]) {
            continue;
        }
        const MirrorSource& source = shared_[at];
        const MasterAnswer answer = source.fetch(target("/api/head"));
        if (answer.status == kMisdirectedStatus) {
            self_[at] = true;
            const std::lock_guard lock(mutex_);
            if (!source.master && status_.peersKnown > 0) {
                --status_.peersKnown;
            }
            log::info("relay: {} is this relay itself; it is left out of the shared list", source.name);
            continue;
        }
        if (!answer.error.empty() || (answer.status != kOk && answer.status != kUnavailable)) {
            noteMasterSilence(source.name);
            continue;
        }
        if (source.master) {
            noteMasterAnswer(source.name, now);
        } else {
            ++answering;
        }
        if (answer.status != kOk) {
            continue;
        }
        std::uint64_t seq = 0;
        try {
            seq = checkSignedHead(Bytes(answer.body.begin(), answer.body.end()), registry_.root(), now).head.seq;
        } catch (const std::exception& bad) {
            noteError(source.name + " named a head that does not read: " + bad.what());
            continue;
        }
        const bool better = seq > bestSeq || (seq == bestSeq && best != nullptr && best->master && !source.master);
        if (better) {
            best = &source;
            bestSeq = seq;
        }
    }
    ++round_;
    {
        const std::lock_guard lock(mutex_);
        status_.peersAnswering = answering;
    }
    if (best != nullptr) {
        (void)pollFrom(*best, now);
    }
}

std::string Mirror::target(const std::string& path) const
{
    if (node_.empty()) {
        return path;
    }
    return path + (path.find('?') == std::string::npos ? "?" : "&") + kNodeParam + "=" + node_;
}

MirrorStatus Mirror::status() const
{
    const std::lock_guard lock(mutex_);
    return status_;
}

}  // namespace bazarish::registry
