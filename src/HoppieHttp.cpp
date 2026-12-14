#include "HoppieHttp.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#endif

// The offline controller test supplies WinHTTP declarations before including
// this translation unit. Production builds always use the platform headers.
#if defined(_WIN32) || defined(YAL_HTTP_TEST_WINHTTP)
#define YAL_HTTP_WINDOWS_BACKEND
#else
#include <curl/curl.h>
#endif

namespace yal::http {
namespace {
using Clock = std::chrono::steady_clock;

bool EqualAscii(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const auto lower = [](unsigned char c) {
            return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
        };
        if (lower(a[i]) != lower(b[i])) return false;
    }
    return true;
}

std::string_view Trim(std::string_view value) {
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
        value.remove_prefix(1);
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t'))
        value.remove_suffix(1);
    return value;
}

bool ValidWeatherRequest(const Request& request) {
    if (request.key.empty() || request.key.size() > 256 || request.station.size() != 4)
        return false;
    for (unsigned char c : request.key)
        if (c < 0x21 || c > 0x7e || c == '\\' || c == '\'' || c == '"') return false;
    for (unsigned char c : request.station)
        if (c < 'A' || c > 'Z') return false;
    return true;
}

struct Transfer {
    const Request& request;
    Clock::time_point deadline;
    Result result;
    const char* failure = nullptr;

    bool Stop() noexcept {
        if (failure) return true;
        try {
            if (request.cancelled && request.cancelled()) failure = "HTTP_CANCELLED";
        } catch (...) {
            failure = "HTTP_CANCEL_CHECK_FAILED";
        }
        if (!failure && Clock::now() >= deadline) failure = "HTTP_EXPIRED";
        return failure != nullptr;
    }

    void Fail(const char* code) noexcept {
        if (!failure) failure = code;
    }

    Result Finish() {
        Stop();
        if (!failure && result.status != 200) Fail("HTTP_STATUS");
        if (failure) {
            result.ok = false;
            result.body.clear();
            result.error = failure;
        } else {
            result.ok = true;
        }
        return std::move(result);
    }
};
} // namespace

namespace testing {
std::size_t BodyLimit(Endpoint endpoint) {
    return endpoint == Endpoint::SiWeather ? 65536 : 262144;
}

std::string PercentEncode(std::string_view value) {
    constexpr char hex[] = "0123456789ABCDEF";
    std::string encoded;
    for (unsigned char c : value) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~') {
            encoded.push_back(static_cast<char>(c));
        } else {
            encoded.push_back('%');
            encoded.push_back(hex[c >> 4]);
            encoded.push_back(hex[c & 15]);
        }
    }
    return encoded;
}

std::string FixedUrl(const Request& request) {
    switch (request.endpoint) {
    case Endpoint::Hoppie:
        return "https://www.hoppie.nl/acars/system/connect.html";
    case Endpoint::SiAcars:
        return "https://acars.sayintentions.ai/acars/system/connect.html";
    case Endpoint::SiWeather:
        return "https://portal.sayintentions.ai/api/mep/getWX?key=" +
               PercentEncode(request.key) + "&icao=" + PercentEncode(request.station);
    }
    return {};
}

bool AppendBounded(std::string& body, const char* data, std::size_t size,
                   std::size_t limit) {
    if (body.size() > limit || size > limit - body.size() || (size && !data)) {
        body.clear();
        return false;
    }
    if (size) body.append(data, size);
    return true;
}

bool IsIdentityEncoding(std::string_view value) {
    value = Trim(value);
    if (value.empty()) return true;
    for (;;) {
        const auto comma = value.find(',');
        if (!EqualAscii(Trim(value.substr(0, comma)), "identity")) return false;
        if (comma == std::string_view::npos) return true;
        value.remove_prefix(comma + 1);
    }
}

Clock::time_point EffectiveDeadline(Clock::time_point requested, Clock::time_point now) {
    const auto maximum = now > Clock::time_point::max() - std::chrono::seconds(15)
        ? Clock::time_point::max() : now + std::chrono::seconds(15);
    return requested == Clock::time_point{} ? maximum : std::min(requested, maximum);
}

long RemainingMilliseconds(Clock::time_point deadline, Clock::time_point now) {
    if (deadline <= now) return 0;
    if (now <= Clock::time_point::max() - std::chrono::seconds(15) &&
        deadline >= now + std::chrono::seconds(15)) return 15000;
    const auto value = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
    return std::max(1L, static_cast<long>(value.count()));
}
} // namespace testing

namespace {
#ifdef YAL_HTTP_WINDOWS_BACKEND

struct WinEvent {
    DWORD status = 0;
    DWORD size = 0;
};

struct WinContext {
    std::mutex mutex;
    std::condition_variable changed;
    std::array<WinEvent, 8> events{};
    std::size_t begin = 0, count = 0;
    std::atomic<unsigned> callbacks{0};
    bool closing = false, overflow = false;
};

void CALLBACK StatusCallback(HINTERNET, DWORD_PTR value, DWORD status,
                             void*, DWORD size) noexcept {
    if (!value) return;
    auto& context = *reinterpret_cast<WinContext*>(value);
    context.callbacks.fetch_add(1, std::memory_order_acquire);
    std::lock_guard<std::mutex> lock(context.mutex);
    // Never call WinHTTP/SDK functions, retain callback-owned pointers, or allocate.
    if (status == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) {
        context.closing = true;
    } else if (status == WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE ||
               status == WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE ||
               status == WINHTTP_CALLBACK_STATUS_READ_COMPLETE ||
               status == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR) {
        if (context.count == context.events.size()) context.overflow = true;
        else {
            context.events[(context.begin + context.count) % context.events.size()] = {status, size};
            ++context.count;
        }
    }
    context.callbacks.fetch_sub(1, std::memory_order_release);
    context.changed.notify_all();
}

class WinController {
public:
    explicit WinController(Transfer& transfer) : transfer_(transfer) {}
    ~WinController() { Close(); }

    void Run() {
        const bool weather = transfer_.request.endpoint == Endpoint::SiWeather;
        const wchar_t* host = transfer_.request.endpoint == Endpoint::Hoppie ? L"www.hoppie.nl" :
            (weather ? L"portal.sayintentions.ai" : L"acars.sayintentions.ai");
        std::wstring path = L"/acars/system/connect.html";
        if (weather) {
            const std::string query = "/api/mep/getWX?key=" +
                testing::PercentEncode(transfer_.request.key) + "&icao=" +
                testing::PercentEncode(transfer_.request.station);
            path.assign(query.begin(), query.end());
        }
        session_ = WinHttpOpen(L"YAL-HoppieHelper/HTTP", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
        if (!session_) return transfer_.Fail("HTTP_SESSION");
        unloadEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!unloadEvent_) return transfer_.Fail("HTTP_EVENT");
        if (!WinHttpSetOption(session_, WINHTTP_OPTION_UNLOAD_NOTIFY_EVENT,
                              &unloadEvent_, sizeof(unloadEvent_)))
            return transfer_.Fail("HTTP_OPTION");
        unloadRegistered_ = true;
        const int timeout = static_cast<int>(testing::RemainingMilliseconds(transfer_.deadline, Clock::now()));
        if (transfer_.Stop()) return;
        if (!WinHttpSetTimeouts(session_, std::min(timeout, 10000), std::min(timeout, 10000),
                                timeout, timeout)) return transfer_.Fail("HTTP_OPTION");
        connection_ = WinHttpConnect(session_, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (!connection_) return transfer_.Fail("HTTP_CONNECT");
        request_ = WinHttpOpenRequest(connection_, weather ? L"GET" : L"POST", path.c_str(),
                                      nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                      WINHTTP_FLAG_SECURE);
        if (!request_) return transfer_.Fail("HTTP_REQUEST");
        DWORD_PTR context = reinterpret_cast<DWORD_PTR>(&context_);
        DWORD disable = WINHTTP_DISABLE_REDIRECTS;
        DWORD security = 0;
        if (!WinHttpSetOption(request_, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context)) ||
            !WinHttpSetOption(request_, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable)) ||
            !WinHttpSetOption(request_, WINHTTP_OPTION_SECURITY_FLAGS, &security, sizeof(security)))
            return transfer_.Fail("HTTP_OPTION");
        const auto previous = WinHttpSetStatusCallback(request_, StatusCallback,
            WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES, 0);
        if (previous == WINHTTP_INVALID_STATUS_CALLBACK) return transfer_.Fail("HTTP_CALLBACK");
        registered_ = true;
        if (transfer_.request.body.size() > std::numeric_limits<DWORD>::max())
            return transfer_.Fail("HTTP_REQUEST_LIMIT");
        if (transfer_.Stop()) return;
        const wchar_t* headers = weather ? L"Accept-Encoding: identity\r\n" :
            L"Accept-Encoding: identity\r\nContent-Type: application/x-www-form-urlencoded\r\n";
        const DWORD length = weather ? 0 : static_cast<DWORD>(transfer_.request.body.size());
        transfer_.result.submitted = true;
        const BOOL sent = WinHttpSendRequest(request_, headers, static_cast<DWORD>(-1L),
            length ? const_cast<char*>(transfer_.request.body.data()) : WINHTTP_NO_REQUEST_DATA,
            length, length, context);
        const DWORD sendError = sent ? ERROR_SUCCESS : GetLastError();
        if (!Await(sent, sendError, WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE)) return;
        if (transfer_.Stop()) return;
        const BOOL received = WinHttpReceiveResponse(request_, nullptr);
        const DWORD receiveError = received ? ERROR_SUCCESS : GetLastError();
        if (!Await(received, receiveError, WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE)) return;
        DWORD status = 0, bytes = sizeof(status);
        if (!WinHttpQueryHeaders(request_, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &status, &bytes, WINHTTP_NO_HEADER_INDEX))
            return transfer_.Fail("HTTP_HEADERS");
        transfer_.result.status = static_cast<long>(status);
        if (!CheckEncoding()) return;
        for (;;) {
            if (transfer_.Stop()) return;
            const BOOL read = WinHttpReadData(request_, buffer_.data(),
                static_cast<DWORD>(buffer_.size()), nullptr);
            const DWORD readError = read ? ERROR_SUCCESS : GetLastError();
            DWORD size = 0;
            if (!Await(read, readError, WINHTTP_CALLBACK_STATUS_READ_COMPLETE, &size)) return;
            if (size == 0) return;
            if (size > buffer_.size() || !testing::AppendBounded(transfer_.result.body, buffer_.data(),
                    size, testing::BodyLimit(transfer_.request.endpoint)))
                return transfer_.Fail("HTTP_BODY_LIMIT");
        }
    }

    void Close() noexcept {
        if (request_) {
            const HINTERNET handle = std::exchange(request_, nullptr);
            // Only this controller closes. Run has returned from every WinHTTP call.
            if (!WinHttpCloseHandle(handle)) transfer_.Fail("HTTP_CLOSE");
            if (registered_) {
                std::unique_lock<std::mutex> lock(context_.mutex);
                // No timeout: freeing context/buffers before the last callback is unsafe.
                // In particular a failed OS close cannot justify a use-after-free.
                context_.changed.wait(lock, [&] {
                    return context_.closing && context_.callbacks.load(std::memory_order_acquire) == 0;
                });
            }
        }
        if (connection_) {
            if (!WinHttpCloseHandle(std::exchange(connection_, nullptr))) transfer_.Fail("HTTP_CLOSE");
        }
        if (session_) {
            if (!WinHttpCloseHandle(std::exchange(session_, nullptr))) transfer_.Fail("HTTP_CLOSE");
        }
        if (unloadEvent_) {
            // Unlike an in-callback counter, WinHTTP's session event establishes
            // that the final callback has actually returned (safe DLL unload).
            if (unloadRegistered_) {
                while (WaitForSingleObject(unloadEvent_, INFINITE) != WAIT_OBJECT_0) {
                    transfer_.Fail("HTTP_QUIESCENCE");
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
            }
            if (!CloseHandle(std::exchange(unloadEvent_, nullptr))) transfer_.Fail("HTTP_CLOSE");
        }
    }

private:
    bool Await(BOOL accepted, DWORD error, DWORD expected, DWORD* size = nullptr) {
        if (!accepted && error != ERROR_IO_PENDING) {
            transfer_.Fail("HTTP_TRANSPORT");
            return false;
        }
        // The issuing function has returned even when its callback ran inline.
        for (;;) {
            if (transfer_.Stop()) return false;
            std::unique_lock<std::mutex> lock(context_.mutex);
            if (context_.overflow || context_.closing) {
                transfer_.Fail("HTTP_CALLBACK_SEQUENCE");
                return false;
            }
            if (context_.count) {
                const WinEvent event = context_.events[context_.begin];
                context_.begin = (context_.begin + 1) % context_.events.size();
                --context_.count;
                if (event.status != expected) {
                    transfer_.Fail(event.status == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR ?
                                   "HTTP_TRANSPORT" : "HTTP_CALLBACK_SEQUENCE");
                    return false;
                }
                if (size) *size = event.size;
                return true;
            }
            // The supplied API has a predicate, not an external wake handle. Poll
            // it at most every 10 ms while callback completion wakes immediately.
            context_.changed.wait_until(lock, std::min(transfer_.deadline,
                                                       Clock::now() + std::chrono::milliseconds(10)));
        }
    }

    bool CheckEncoding() {
        DWORD index = 0;
        for (unsigned fields = 0; fields < 32; ++fields) {
            std::array<wchar_t, 256> value{};
            DWORD bytes = static_cast<DWORD>(value.size() * sizeof(wchar_t));
            if (!WinHttpQueryHeaders(request_, WINHTTP_QUERY_CONTENT_ENCODING,
                    WINHTTP_HEADER_NAME_BY_INDEX, value.data(), &bytes, &index)) {
                if (GetLastError() == ERROR_WINHTTP_HEADER_NOT_FOUND) return true;
                transfer_.Fail("HTTP_HEADERS");
                return false;
            }
            if (bytes % sizeof(wchar_t) || bytes >= value.size() * sizeof(wchar_t)) {
                transfer_.Fail("HTTP_HEADERS");
                return false;
            }
            std::string encoding;
            for (std::size_t i = 0; i < bytes / sizeof(wchar_t); ++i) {
                if (static_cast<unsigned long>(value[i]) > 127) {
                    transfer_.Fail("HTTP_ENCODING");
                    return false;
                }
                encoding.push_back(static_cast<char>(value[i]));
            }
            if (!testing::IsIdentityEncoding(encoding)) {
                transfer_.Fail("HTTP_ENCODING");
                return false;
            }
        }
        transfer_.Fail("HTTP_HEADERS");
        return false;
    }

    Transfer& transfer_;
    WinContext context_;
    std::array<char, testing::kReadChunk> buffer_{};
    HINTERNET session_ = nullptr, connection_ = nullptr, request_ = nullptr;
    HANDLE unloadEvent_ = nullptr;
    bool registered_ = false;
    bool unloadRegistered_ = false;
};

void Perform(Transfer& transfer) {
    WinController controller(transfer);
    controller.Run();
    controller.Close();
}

#else

struct CurlContext {
    Transfer& transfer;
    std::size_t headerBytes = 0;
};

size_t WriteBody(char* data, size_t size, size_t count, void* value) noexcept {
    auto& transfer = static_cast<CurlContext*>(value)->transfer;
    if (transfer.Stop()) return 0;
    if (size && count > std::numeric_limits<size_t>::max() / size) {
        transfer.Fail("HTTP_BODY_LIMIT");
        return 0;
    }
    const size_t total = size * count;
    try {
        const auto limit = testing::BodyLimit(transfer.request.endpoint);
        if (transfer.result.body.size() > limit || total > limit - transfer.result.body.size()) {
            transfer.result.body.clear();
            transfer.Fail("HTTP_BODY_LIMIT");
            return 0;
        }
        // CURLOPT_BUFFERSIZE is advisory. Even an oversized library callback is
        // consumed in bounded chunks, after checking the whole size for overflow.
        for (size_t offset = 0; offset < total;) {
            const auto part = std::min(total - offset, testing::kReadChunk);
            testing::AppendBounded(transfer.result.body, data + offset, part, limit);
            offset += part;
        }
    } catch (...) {
        transfer.Fail("HTTP_RESOURCE");
        return 0;
    }
    return total;
}

size_t ReadHeader(char* data, size_t size, size_t count, void* value) noexcept {
    auto& context = *static_cast<CurlContext*>(value);
    auto& transfer = context.transfer;
    if (transfer.Stop()) return 0;
    constexpr size_t limit = 65536;
    if ((size && count > std::numeric_limits<size_t>::max() / size) ||
        size * count > limit - context.headerBytes) {
        transfer.Fail("HTTP_HEADERS");
        return 0;
    }
    const size_t total = size * count;
    context.headerBytes += total;
    std::string_view line(data, total);
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.remove_suffix(1);
    // Reject obsolete folding instead of overlooking a continued encoding value.
    if (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
        transfer.Fail("HTTP_HEADERS");
        return 0;
    }
    const auto colon = line.find(':');
    if (colon != std::string_view::npos && EqualAscii(Trim(line.substr(0, colon)), "content-encoding") &&
        !testing::IsIdentityEncoding(line.substr(colon + 1))) {
        transfer.Fail("HTTP_ENCODING");
        return 0;
    }
    return total;
}

int Progress(void* value, curl_off_t, curl_off_t, curl_off_t, curl_off_t) noexcept {
    return static_cast<CurlContext*>(value)->transfer.Stop() ? 1 : 0;
}

void Perform(Transfer& transfer) {
    const curl_version_info_data* version = curl_version_info(CURLVERSION_NOW);
    if (!version || !(version->features & CURL_VERSION_ASYNCHDNS))
        return transfer.Fail("HTTP_ASYNC_DNS_REQUIRED");
    if (!(version->features & CURL_VERSION_SSL)) return transfer.Fail("HTTP_TLS_REQUIRED");
    CurlContext context{transfer};
    const std::string url = testing::FixedUrl(transfer.request);
    using Easy = std::unique_ptr<CURL, decltype(&curl_easy_cleanup)>;
    Easy curl(curl_easy_init(), curl_easy_cleanup);
    if (!curl) return transfer.Fail("HTTP_SESSION");
    if (transfer.Stop()) return;
    const long timeout = testing::RemainingMilliseconds(transfer.deadline, Clock::now());
    auto option = [&](CURLoption name, auto argument) {
        if (curl_easy_setopt(curl.get(), name, argument) == CURLE_OK) return true;
        transfer.Fail("HTTP_OPTION");
        return false;
    };
    if (!option(CURLOPT_URL, url.c_str()) ||
        !option(CURLOPT_NOSIGNAL, 1L) ||
        !option(CURLOPT_SSL_VERIFYPEER, 1L) || !option(CURLOPT_SSL_VERIFYHOST, 2L) ||
        !option(CURLOPT_FOLLOWLOCATION, 0L) || !option(CURLOPT_MAXREDIRS, 0L) ||
        !option(CURLOPT_TIMEOUT_MS, timeout) ||
        !option(CURLOPT_CONNECTTIMEOUT_MS, std::min(10000L, timeout)) ||
        !option(CURLOPT_ACCEPT_ENCODING, "identity") ||
        !option(CURLOPT_HTTP_CONTENT_DECODING, 0L) ||
        !option(CURLOPT_BUFFERSIZE, static_cast<long>(testing::kReadChunk)) ||
        !option(CURLOPT_USERAGENT, "YAL-HoppieHelper/HTTP") ||
        !option(CURLOPT_WRITEFUNCTION, WriteBody) || !option(CURLOPT_WRITEDATA, &context) ||
        !option(CURLOPT_HEADERFUNCTION, ReadHeader) || !option(CURLOPT_HEADERDATA, &context) ||
        !option(CURLOPT_NOPROGRESS, 0L) || !option(CURLOPT_XFERINFOFUNCTION, Progress) ||
        !option(CURLOPT_XFERINFODATA, &context)) return;
#if LIBCURL_VERSION_NUM >= 0x075500
    if (!option(CURLOPT_PROTOCOLS_STR, "https")) return;
#else
    if (!option(CURLOPT_PROTOCOLS, static_cast<long>(CURLPROTO_HTTPS))) return;
#endif
    if (transfer.request.endpoint == Endpoint::SiWeather) {
        if (!option(CURLOPT_HTTPGET, 1L)) return;
    } else {
        if (transfer.request.body.size() > static_cast<std::uintmax_t>(
                std::numeric_limits<curl_off_t>::max())) return transfer.Fail("HTTP_REQUEST_LIMIT");
        if (!option(CURLOPT_POST, 1L) ||
            !option(CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(transfer.request.body.size())) ||
            !option(CURLOPT_POSTFIELDS, transfer.request.body.data())) return;
        // libcurl's POST default is application/x-www-form-urlencoded.
    }
    if (transfer.Stop()) return;
    transfer.result.submitted = true;
    const CURLcode performed = curl_easy_perform(curl.get());
    if (curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &transfer.result.status) != CURLE_OK)
        transfer.Fail("HTTP_STATUS_QUERY");
    transfer.Stop();
    if (performed != CURLE_OK) transfer.Fail(performed == CURLE_OPERATION_TIMEDOUT ?
                                            "HTTP_EXPIRED" : "HTTP_TRANSPORT");
}
#endif
} // namespace

Result Execute(const Request& request) {
    Transfer transfer{request, testing::EffectiveDeadline(request.deadline, Clock::now()), {}, nullptr};
    try {
        if (transfer.Stop()) return transfer.Finish();
        if (request.endpoint != Endpoint::Hoppie && request.endpoint != Endpoint::SiAcars &&
            request.endpoint != Endpoint::SiWeather) transfer.Fail("HTTP_ENDPOINT");
        else if (request.endpoint == Endpoint::SiWeather && !ValidWeatherRequest(request))
            transfer.Fail("HTTP_WEATHER_REQUEST");
        else Perform(transfer);
    } catch (...) {
        transfer.Fail("HTTP_RESOURCE");
    }
    return transfer.Finish();
}
} // namespace yal::http
