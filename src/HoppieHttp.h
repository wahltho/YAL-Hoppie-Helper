#pragma once

#include <chrono>
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>

namespace yal::http {

enum class Endpoint { Hoppie, SiAcars, SiWeather };

struct Request {
    Endpoint endpoint = Endpoint::Hoppie;
    std::string body, key, station;
    // An unset deadline means 15 seconds from Execute entry.
    std::chrono::steady_clock::time_point deadline{};
    // Called only on the executing thread; must be nonblocking and thread-safe.
    std::function<bool()> cancelled;
};

struct Result {
    bool ok = false;
    // Conservative: a send was attempted, not proof of receipt or delivery.
    bool submitted = false;
    std::string body, error;
    long status = 0;
};

// Blocking worker-thread entry point; no SDK calls or logging. The caller owns
// libcurl global initialization/cleanup and joins all Execute calls before cleanup.
// Only a complete HTTP 200 response has ok=true/body populated; application-level
// ACARS and weather validation remains the caller's responsibility.
Result Execute(const Request& request);

// Pure test seams; no endpoint overrides or provider traffic are exposed.
namespace testing {
constexpr std::size_t kReadChunk = 16384;
std::size_t BodyLimit(Endpoint endpoint);
std::string PercentEncode(std::string_view value);
std::string FixedUrl(const Request& request);
bool AppendBounded(std::string& body, const char* data, std::size_t size,
                   std::size_t limit);
bool IsIdentityEncoding(std::string_view value);
std::chrono::steady_clock::time_point EffectiveDeadline(
    std::chrono::steady_clock::time_point requested,
    std::chrono::steady_clock::time_point now);
long RemainingMilliseconds(std::chrono::steady_clock::time_point deadline,
                           std::chrono::steady_clock::time_point now);
} // namespace testing
} // namespace yal::http
