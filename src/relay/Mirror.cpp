// Bazarish project (c) 2026
#include "Mirror.hpp"

#include "bazarish/HttpClient.hpp"
#include "bazarish/Log.hpp"
#include "bazarish/StopWake.hpp"

#include <utility>

namespace bazarish::registry {

namespace {

constexpr int kOk = 200;
constexpr int kNoContent = 204;
constexpr int kConflict = 409;
constexpr std::chrono::seconds kReadTimeout{180};

}  // namespace

Mirror::Mirror(Registry& registry, MasterLink master, const std::chrono::seconds period, Clock clock)
    : registry_(registry), master_(std::move(master)), period_(period), clock_(std::move(clock))
{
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
    const Head current = registry_.head();
    http::ClientRequest request;
    request.method = "GET";
    request.target = "http://" + master_.address + "/api/update?since=" + std::to_string(current.seq);
    request.headers["Host"] = master_.address;
    http::ClientOptions options;
    options.readTimeout = kReadTimeout;
    const http::ClientResponse response = http::request(master_.proxyHost, master_.proxyPort, request, options);
    const std::uint64_t now = clock_();
    if (!response.error.empty()
        || (response.status != kOk && response.status != kNoContent && response.status != kConflict)) {
        const std::lock_guard lock(mutex_);
        status_.lastError = response.error.empty() ? "master answered " + std::to_string(response.status) : response.error;
        log::warn("relay: the master is out of reach: {}", status_.lastError);
        return;
    }
    {
        const std::lock_guard lock(mutex_);
        status_.lastContact = now;
        status_.lastError.clear();
    }
    if (response.status == kConflict) {
        const std::lock_guard lock(mutex_);
        status_.stuckAtSeq = current.seq;
        status_.stuckReason = "the master does not know this node's head " + std::to_string(current.seq);
        log::error("relay: stuck: {}", status_.stuckReason);
        return;
    }
    if (response.status == kNoContent) {
        const std::lock_guard lock(mutex_);
        status_.stuckAtSeq.reset();
        status_.stuckReason.clear();
        return;
    }
    try {
        const Update update = decodeUpdate(Bytes(response.body.begin(), response.body.end()));
        registry_.apply(update, now);
        const std::lock_guard lock(mutex_);
        status_.lastApplied = now;
        status_.stuckAtSeq.reset();
        status_.stuckReason.clear();
        log::info("relay: head {} taken in", registry_.head().seq);
    } catch (const std::exception& refusal) {
        const std::lock_guard lock(mutex_);
        status_.stuckAtSeq = current.seq;
        status_.stuckReason = refusal.what();
        log::error("relay: stuck at head {}: {}", current.seq, status_.stuckReason);
    }
}

MirrorStatus Mirror::status() const
{
    const std::lock_guard lock(mutex_);
    return status_;
}

}  // namespace bazarish::registry
