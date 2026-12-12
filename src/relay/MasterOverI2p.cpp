// Bazarish project (c) 2026
#include "MasterOverI2p.hpp"

#include "bazarish/I2pHttp.hpp"

#include <chrono>
#include <utility>

namespace bazarish::registry {

namespace {

constexpr std::chrono::seconds kDialTimeout{90};
constexpr std::chrono::seconds kReadTimeout{180};
constexpr std::size_t kMaxUpdateBytes = 256 * 1024 * 1024;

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

}  // namespace bazarish::registry
