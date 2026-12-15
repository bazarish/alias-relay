// Bazarish project (c) 2026
#include "MasterOverI2p.hpp"

#include "bazarish/I2pHttp.hpp"
#include "bazarish/SealedPeer.hpp"

#include <chrono>
#include <utility>

namespace bazarish::registry {

namespace {

constexpr std::chrono::seconds kDialTimeout{90};
constexpr std::chrono::seconds kReadTimeout{180};
constexpr std::size_t kMaxUpdateBytes = 256 * 1024 * 1024;
constexpr int kHttpOk = 200;

std::optional<Bytes> askNode(i2p::Endpoint& endpoint, const std::string& host, const std::string& method,
    const std::string& path, const Bytes& body)
{
    const std::unique_ptr<i2p::Stream> stream = endpoint.connect(host, kDialTimeout);
    if (!stream) {
        return std::nullopt;
    }
    stream->setReadTimeout(kReadTimeout);
    const std::map<std::string, std::string> headers = body.empty()
        ? std::map<std::string, std::string>{}
        : std::map<std::string, std::string>{{"Content-Type", "application/octet-stream"}};
    stream->writeAll(viewOf(buildI2pHttpRequest(method, host, path, headers, body.size())));
    if (!body.empty()) {
        stream->writeAll(body);
    }
    const I2pHttpResponse response = readI2pHttpResponse(*stream, kMaxUpdateBytes);
    if (response.status != kHttpOk) {
        return std::nullopt;
    }
    return Bytes(response.body.begin(), response.body.end());
}

}  // namespace

MasterFetch masterOverI2p(std::shared_ptr<i2p::Endpoint> endpoint, std::string address)
{
    return [endpoint = std::move(endpoint), address = std::move(address)](const std::string& target) {
        MasterAnswer answer;
        try {
            const std::unique_ptr<i2p::Stream> stream = endpoint->connect(address, kDialTimeout);
            if (!stream) {
                answer.error = "the master's lease set was not found";
                return answer;
            }
            stream->setReadTimeout(kReadTimeout);
            const std::string request = buildI2pHttpRequest("GET", address, target, {}, 0);
            stream->writeAll(viewOf(request));
            I2pHttpResponse response = readI2pHttpResponse(*stream, kMaxUpdateBytes);
            answer.status = response.status;
            answer.body = std::move(response.body);
        } catch (const std::exception& error) {
            answer.error = error.what();
        }
        return answer;
    };
}

MasterFetch nodeOverI2p(std::shared_ptr<i2p::Endpoint> endpoint, std::shared_ptr<peer::Client> peers, std::string address)
{
    return [endpoint = std::move(endpoint), peers = std::move(peers), address = std::move(address)](
               const std::string& target) {
        MasterAnswer answer;
        try {
            const std::optional<tunnel::Response> response = peers->ask(peer::parseAddress(address),
                peer::requestFor("GET", target, {}),
                [&endpoint](const std::string& host, const std::string& method, const std::string& path,
                    const Bytes& body) { return askNode(*endpoint, host, method, path, body); });
            if (!response.has_value()) {
                answer.error = "no answer over the node channel";
                return answer;
            }
            answer.status = response->status;
            answer.body.assign(response->body.begin(), response->body.end());
        } catch (const std::exception& error) {
            answer.error = error.what();
        }
        return answer;
    };
}

}  // namespace bazarish::registry
