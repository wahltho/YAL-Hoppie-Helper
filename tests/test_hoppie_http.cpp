// Native preflight/pure tests: compile this file with src/HoppieHttp.cpp and libcurl.
// Scripted backends: compile this file alone with YAL_HTTP_TEST_WINHTTP or
// YAL_HTTP_TEST_CURL. Both include the actual implementation; neither opens sockets.
#include "../src/HoppieHttp.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <cwchar>
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <vector>

namespace {
unsigned checks = 0;
void Check(bool condition, const char* label) {
    ++checks;
    if (!condition) throw std::runtime_error(label);
}
} // namespace

#ifdef YAL_HTTP_TEST_WINHTTP
// Minimal ABI-neutral WinHTTP shim for running the production controller offline
// on non-Windows hosts. A real Windows cross-compile remains a separate check.
using BOOL = int;
using DWORD = std::uint32_t;
using DWORD_PTR = std::uintptr_t;
using HINTERNET = void*;
struct FakeEvent {
    std::mutex mutex;
    std::condition_variable changed;
    bool signaled = false, callbackReturned = false, sessionClosed = false;
};
using HANDLE = FakeEvent*;
#define CALLBACK
using WINHTTP_STATUS_CALLBACK = void (*)(HINTERNET, DWORD_PTR, DWORD, void*, DWORD);
constexpr BOOL TRUE = 1, FALSE = 0;
constexpr DWORD ERROR_SUCCESS = 0, ERROR_IO_PENDING = 997;
constexpr DWORD ERROR_WINHTTP_HEADER_NOT_FOUND = 12150;
constexpr DWORD WINHTTP_FLAG_ASYNC = 1, WINHTTP_FLAG_SECURE = 2;
constexpr DWORD WINHTTP_ACCESS_TYPE_DEFAULT_PROXY = 0, INTERNET_DEFAULT_HTTPS_PORT = 443;
constexpr DWORD WINHTTP_OPTION_CONTEXT_VALUE = 1, WINHTTP_OPTION_DISABLE_FEATURE = 2;
constexpr DWORD WINHTTP_OPTION_SECURITY_FLAGS = 3, WINHTTP_DISABLE_REDIRECTS = 2;
constexpr DWORD WINHTTP_OPTION_UNLOAD_NOTIFY_EVENT = 4;
constexpr DWORD WAIT_OBJECT_0 = 0, INFINITE = 0xffffffff;
constexpr DWORD WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING = 1;
constexpr DWORD WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE = 2;
constexpr DWORD WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE = 3;
constexpr DWORD WINHTTP_CALLBACK_STATUS_READ_COMPLETE = 4;
constexpr DWORD WINHTTP_CALLBACK_STATUS_REQUEST_ERROR = 5;
constexpr DWORD WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS = 0x7f, WINHTTP_CALLBACK_FLAG_HANDLES = 0x80;
constexpr DWORD WINHTTP_QUERY_STATUS_CODE = 10, WINHTTP_QUERY_FLAG_NUMBER = 0x100;
constexpr DWORD WINHTTP_QUERY_CONTENT_ENCODING = 11;
constexpr const wchar_t* WINHTTP_NO_PROXY_NAME = nullptr;
constexpr const wchar_t* WINHTTP_NO_PROXY_BYPASS = nullptr;
constexpr const wchar_t* WINHTTP_NO_REFERER = nullptr;
constexpr const wchar_t** WINHTTP_DEFAULT_ACCEPT_TYPES = nullptr;
constexpr const wchar_t* WINHTTP_HEADER_NAME_BY_INDEX = nullptr;
constexpr DWORD* WINHTTP_NO_HEADER_INDEX = nullptr;
constexpr void* WINHTTP_NO_REQUEST_DATA = nullptr;
#define WINHTTP_INVALID_STATUS_CALLBACK reinterpret_cast<WINHTTP_STATUS_CALLBACK>(-1)

namespace winfake {
struct State {
    std::thread::id controller;
    WINHTTP_STATUS_CALLBACK callback = nullptr;
    DWORD_PTR context = 0;
    DWORD error = 0, status = 200, failOption = 0;
    std::string body = "ok", method, host, path, headers;
    std::vector<std::wstring> encodings;
    std::vector<std::thread> threads;
    std::size_t offset = 0;
    int calls = 0, closed = 0;
    bool asynchronous = false, callbackFail = false, sendFail = false;
    bool pendingSend = false, pendingRead = false, ioPending = false, burst = false;
    bool sent = false, readStarted = false, closingFinished = false;
    bool eventFail = false;
    HANDLE unload = nullptr;
    void* readBuffer = nullptr;
} state;
void OnController() {
    Check(state.controller == std::this_thread::get_id(), "WinHTTP called outside controller");
    ++state.calls;
}
HINTERNET Handle(int number) { return reinterpret_cast<HINTERNET>(static_cast<std::uintptr_t>(number)); }
void Emit(DWORD status, DWORD size = 0) {
    state.callback(Handle(3), state.context, status, nullptr, size);
}
void Complete(DWORD status, DWORD size = 0) {
    if (state.asynchronous) {
        state.threads.emplace_back([=] {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            Emit(status, size);
        });
    } else Emit(status, size);
}
void Join() { for (auto& thread : state.threads) thread.join(); state.threads.clear(); }
void Reset() { Join(); state = State{}; }
std::string Narrow(const wchar_t* value) {
    std::wstring text(value); return std::string(text.begin(), text.end());
}
} // namespace winfake

DWORD GetLastError() { return winfake::state.error; }
HANDLE CreateEventW(void*, BOOL manual, BOOL initial, const wchar_t*) {
    winfake::OnController(); Check(manual && !initial, "manual unsignaled event");
    return winfake::state.eventFail ? nullptr : new FakeEvent;
}
DWORD WaitForSingleObject(HANDLE event, DWORD timeout) {
    winfake::OnController(); Check(timeout == INFINITE, "no premature callback lifetime timeout");
    std::unique_lock<std::mutex> lock(event->mutex);
    event->changed.wait(lock, [&] { return event->signaled; });
    Check(event->sessionClosed, "session closed before quiescence wait completes");
    if (winfake::state.callback) Check(event->callbackReturned, "last callback fully returned");
    return WAIT_OBJECT_0;
}
BOOL CloseHandle(HANDLE event) { winfake::OnController(); delete event; return TRUE; }
HINTERNET WinHttpOpen(const wchar_t*, DWORD, const wchar_t*, const wchar_t*, DWORD flags) {
    winfake::state.controller = std::this_thread::get_id();
    winfake::OnController(); Check(flags == WINHTTP_FLAG_ASYNC, "async required");
    return winfake::Handle(1);
}
BOOL WinHttpSetTimeouts(HINTERNET, int resolve, int connect, int send, int receive) {
    winfake::OnController();
    Check(resolve > 0 && resolve <= 10000 && connect > 0 && connect <= 10000, "connect bound");
    Check(send > 0 && send <= 15000 && receive > 0 && receive <= 15000, "total bound");
    return TRUE;
}
HINTERNET WinHttpConnect(HINTERNET, const wchar_t* host, DWORD port, DWORD) {
    winfake::OnController(); Check(port == 443, "HTTPS port");
    winfake::state.host = winfake::Narrow(host); return winfake::Handle(2);
}
HINTERNET WinHttpOpenRequest(HINTERNET, const wchar_t* method, const wchar_t* path,
                            const wchar_t*, const wchar_t*, const wchar_t**, DWORD flags) {
    winfake::OnController(); Check(flags == WINHTTP_FLAG_SECURE, "TLS required");
    winfake::state.method = winfake::Narrow(method); winfake::state.path = winfake::Narrow(path);
    return winfake::Handle(3);
}
BOOL WinHttpSetOption(HINTERNET, DWORD option, void* value, DWORD) {
    winfake::OnController();
    if (option == winfake::state.failOption) return FALSE;
    if (option == WINHTTP_OPTION_UNLOAD_NOTIFY_EVENT) winfake::state.unload = *static_cast<HANDLE*>(value);
    if (option == WINHTTP_OPTION_CONTEXT_VALUE) winfake::state.context = *static_cast<DWORD_PTR*>(value);
    if (option == WINHTTP_OPTION_SECURITY_FLAGS) Check(*static_cast<DWORD*>(value) == 0, "verify TLS flags");
    if (option == WINHTTP_OPTION_DISABLE_FEATURE)
        Check(*static_cast<DWORD*>(value) == WINHTTP_DISABLE_REDIRECTS, "disable redirects");
    return TRUE;
}
WINHTTP_STATUS_CALLBACK WinHttpSetStatusCallback(HINTERNET, WINHTTP_STATUS_CALLBACK callback,
                                                DWORD flags, DWORD_PTR) {
    winfake::OnController();
    if (winfake::state.callbackFail) return WINHTTP_INVALID_STATUS_CALLBACK;
    Check((flags & WINHTTP_CALLBACK_FLAG_HANDLES) != 0, "closing notification required");
    winfake::state.callback = callback; return nullptr;
}
BOOL WinHttpSendRequest(HINTERNET, const wchar_t* headers, DWORD, void*, DWORD size,
                        DWORD total, DWORD_PTR context) {
    winfake::OnController(); Check(context == winfake::state.context && context, "context installed");
    Check(size == total, "send buffer snapshot"); winfake::state.headers = winfake::Narrow(headers);
    winfake::state.sent = true;
    if (winfake::state.sendFail) { winfake::state.error = 5; return FALSE; }
    if (winfake::state.burst) {
        for (int i = 0; i < 10; ++i) winfake::Emit(WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE);
    } else if (!winfake::state.pendingSend) winfake::Complete(WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE);
    winfake::state.error = ERROR_IO_PENDING;
    return winfake::state.ioPending ? FALSE : TRUE;
}
BOOL WinHttpReceiveResponse(HINTERNET, void*) {
    winfake::OnController(); winfake::Complete(WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE); return TRUE;
}
BOOL WinHttpQueryHeaders(HINTERNET, DWORD query, const wchar_t*, void* data, DWORD* bytes, DWORD* index) {
    winfake::OnController();
    if (query == (WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER)) {
        *static_cast<DWORD*>(data) = winfake::state.status; return TRUE;
    }
    Check(query == WINHTTP_QUERY_CONTENT_ENCODING, "encoding query");
    if (*index >= winfake::state.encodings.size()) {
        winfake::state.error = ERROR_WINHTTP_HEADER_NOT_FOUND; return FALSE;
    }
    const auto& text = winfake::state.encodings[(*index)++];
    if (*bytes < (text.size() + 1) * sizeof(wchar_t)) { winfake::state.error = 122; return FALSE; }
    std::memcpy(data, text.c_str(), (text.size() + 1) * sizeof(wchar_t));
    *bytes = static_cast<DWORD>(text.size() * sizeof(wchar_t)); return TRUE;
}
BOOL WinHttpReadData(HINTERNET, void* buffer, DWORD size, DWORD* read) {
    winfake::OnController(); Check(size <= 16384 && read == nullptr, "bounded async read");
    winfake::state.readStarted = true; winfake::state.readBuffer = buffer;
    if (winfake::state.pendingRead) return TRUE;
    const auto amount = std::min<std::size_t>(size, winfake::state.body.size() - winfake::state.offset);
    std::memcpy(buffer, winfake::state.body.data() + winfake::state.offset, amount);
    winfake::state.offset += amount;
    winfake::Complete(WINHTTP_CALLBACK_STATUS_READ_COMPLETE, static_cast<DWORD>(amount)); return TRUE;
}
BOOL WinHttpCloseHandle(HINTERNET handle) {
    winfake::OnController(); ++winfake::state.closed;
    if (handle == winfake::Handle(3) && winfake::state.callback) {
        // A callback after CloseHandle returns deliberately accesses the saved
        // context and read buffer. ASan catches premature controller destruction.
        winfake::state.threads.emplace_back([] {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            if (winfake::state.pendingRead) {
                std::memset(winfake::state.readBuffer, 'x', 16);
                winfake::Emit(WINHTTP_CALLBACK_STATUS_READ_COMPLETE, 16);
            }
            if (winfake::state.pendingSend) winfake::Emit(WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE);
            winfake::Emit(WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            winfake::state.closingFinished = true;
            auto& event = *winfake::state.unload;
            std::lock_guard<std::mutex> lock(event.mutex);
            event.callbackReturned = true;
            if (event.sessionClosed) event.signaled = true;
            event.changed.notify_all();
        });
    }
    if (handle == winfake::Handle(1) && winfake::state.unload) {
        auto& event = *winfake::state.unload;
        std::lock_guard<std::mutex> lock(event.mutex);
        event.sessionClosed = true;
        if (!winfake::state.callback || event.callbackReturned) event.signaled = true;
        event.changed.notify_all();
    }
    return TRUE;
}
#include "../src/HoppieHttp.cpp"
#elif defined(YAL_HTTP_TEST_CURL)
#include <curl/curl.h>

namespace curlfake {
using Write = size_t (*)(char*, size_t, size_t, void*);
using Progress = int (*)(void*, curl_off_t, curl_off_t, curl_off_t, curl_off_t);
struct State {
    std::map<CURLoption, long long> numbers;
    std::map<CURLoption, std::string> strings;
    std::map<CURLoption, void*> pointers;
    Write write = nullptr, header = nullptr;
    Progress progress = nullptr;
    CURLoption failOption = CURLOPT_LASTENTRY;
    int features = CURL_VERSION_SSL | CURL_VERSION_ASYNCHDNS;
    CURLcode outcome = CURLE_OK;
    std::string body = "ok", encoding = "identity";
    long status = 200;
    int performs = 0, cleanups = 0;
    bool cancelNow = false, cancelInPerform = false, failInfo = false;
} state;
const curl_version_info_data* Version(CURLversion) {
    static curl_version_info_data version{}; version.features = state.features; return &version;
}
CURL* Init() { return reinterpret_cast<CURL*>(&state); }
void Cleanup(CURL*) { ++state.cleanups; }
template<class T> CURLcode SetOption(CURL*, CURLoption option, T value) {
    if (option == state.failOption) return CURLE_UNKNOWN_OPTION;
    if constexpr (std::is_integral_v<T>) state.numbers[option] = value;
    else if constexpr (std::is_convertible_v<T, const char*>) state.strings[option] = value;
    else if constexpr (std::is_convertible_v<T, Write>) {
        if (option == CURLOPT_WRITEFUNCTION) state.write = value; else state.header = value;
    } else if constexpr (std::is_convertible_v<T, Progress>) state.progress = value;
    else state.pointers[option] = value;
    return CURLE_OK;
}
CURLcode Perform(CURL*) {
    ++state.performs;
    if (state.cancelInPerform) state.cancelNow = true;
    if (state.progress(state.pointers[CURLOPT_XFERINFODATA], 0, 0, 0, 0)) return CURLE_ABORTED_BY_CALLBACK;
    for (std::string header : {"HTTP/1.1 " + std::to_string(state.status) + " Result\r\n",
                               "Content-Encoding: " + state.encoding + "\r\n", std::string("\r\n")}) {
        if (state.header(header.data(), 1, header.size(), state.pointers[CURLOPT_HEADERDATA]) != header.size())
            return CURLE_WRITE_ERROR;
    }
    for (std::size_t offset = 0; offset < state.body.size(); offset += 16384) {
        const auto size = std::min<std::size_t>(16384, state.body.size() - offset);
        if (state.write(state.body.data() + offset, 1, size, state.pointers[CURLOPT_WRITEDATA]) != size)
            return CURLE_WRITE_ERROR;
    }
    return state.outcome;
}
CURLcode GetInfo(CURL*, CURLINFO, long* status) {
    *status = state.status; return state.failInfo ? CURLE_BAD_FUNCTION_ARGUMENT : CURLE_OK;
}
} // namespace curlfake
#undef curl_easy_setopt
#undef curl_easy_getinfo
#define curl_version_info curlfake::Version
#define curl_easy_init curlfake::Init
#define curl_easy_cleanup curlfake::Cleanup
#define curl_easy_setopt curlfake::SetOption
#define curl_easy_perform curlfake::Perform
#define curl_easy_getinfo curlfake::GetInfo
#include "../src/HoppieHttp.cpp"
#endif

namespace {
using namespace yal::http;
using Clock = std::chrono::steady_clock;

void PureAndPreflight() {
    Check(testing::BodyLimit(Endpoint::Hoppie) == 262144, "Hoppie cap");
    Check(testing::BodyLimit(Endpoint::SiAcars) == 262144, "ACARS cap");
    Check(testing::BodyLimit(Endpoint::SiWeather) == 65536, "weather cap");
    for (const auto cap : {65536U, 262144U}) {
        std::string body(cap - 1, 'a');
        Check(testing::AppendBounded(body, "b", 1, cap) && body.size() == cap, "exact cap accepted");
        Check(!testing::AppendBounded(body, "c", 1, cap) && body.empty(), "first extra rejects entirety");
        body = "prefix";
        Check(!testing::AppendBounded(body, "x", std::numeric_limits<std::size_t>::max(), cap) && body.empty(),
              "overflow guarded before reading");
    }
    std::string empty;
    Check(testing::AppendBounded(empty, nullptr, 0, 1), "empty append");
    Check(!testing::AppendBounded(empty, nullptr, 1, 1), "null data rejected");
    Check(testing::PercentEncode("Az09-._~") == "Az09-._~", "unreserved encoding");
    Check(testing::PercentEncode("+&=?#% /\r\n") == "%2B%26%3D%3F%23%25%20%2F%0D%0A", "query escaping");
    Check(testing::PercentEncode(std::string("\0\xff", 2)) == "%00%FF", "binary percent encoding");
    Check(testing::IsIdentityEncoding("") && testing::IsIdentityEncoding(" \tIDENTITY\t ") &&
          testing::IsIdentityEncoding("identity, identity"), "identity allowed");
    for (const auto encoding : {"gzip", "identity,gzip", "identity,", "identity\r\nx:1", ",identity"})
        Check(!testing::IsIdentityEncoding(encoding), "unsupported encoding rejected");
    const auto now = Clock::now();
    Check(testing::EffectiveDeadline({}, now) == now + std::chrono::seconds(15), "default deadline");
    Check(testing::EffectiveDeadline(now + std::chrono::hours(1), now) == now + std::chrono::seconds(15),
          "deadline capped");
    Check(testing::EffectiveDeadline(now + std::chrono::seconds(2), now) == now + std::chrono::seconds(2),
          "earlier deadline retained");
    Check(testing::RemainingMilliseconds(now, now) == 0, "expired time");
    Check(testing::RemainingMilliseconds(now + std::chrono::microseconds(1), now) == 1, "positive sub-ms");
    Check(testing::RemainingMilliseconds(now + std::chrono::hours(1), now) == 15000, "timeout capped");
    Check(testing::EffectiveDeadline(Clock::time_point::max(), Clock::time_point::max()) ==
          Clock::time_point::max(), "deadline overflow clamp");
    Request request;
    Check(testing::FixedUrl(request) == "https://www.hoppie.nl/acars/system/connect.html", "Hoppie URL preserved");
    request.endpoint = Endpoint::SiAcars;
    Check(testing::FixedUrl(request) == "https://acars.sayintentions.ai/acars/system/connect.html", "SI URL");
    request.endpoint = Endpoint::SiWeather; request.key = "key+&"; request.station = "EDDF";
    Check(testing::FixedUrl(request) == "https://portal.sayintentions.ai/api/mep/getWX?key=key%2B%26&icao=EDDF",
          "weather GET URL");
    request.cancelled = [] { return true; };
    auto result = Execute(request);
    Check(!result.ok && !result.submitted && result.error == "HTTP_CANCELLED" && result.body.empty(), "preflight cancel");
    request.cancelled = []() -> bool { throw std::runtime_error("SECRET"); };
    Check(Execute(request).error == "HTTP_CANCEL_CHECK_FAILED", "predicate exception sanitized");
    request.cancelled = {}; request.deadline = now - std::chrono::seconds(1);
    Check(Execute(request).error == "HTTP_EXPIRED", "preflight expiry");
    request.deadline = {}; request.endpoint = static_cast<Endpoint>(99);
    Check(Execute(request).error == "HTTP_ENDPOINT", "invalid endpoint");
    request.endpoint = Endpoint::SiWeather;
    for (const auto key : {"", "has space", "line\n", "quote\"", "quote'", "slash\\"}) {
        request.key = key;
        result = Execute(request);
        Check(!result.ok && !result.submitted && result.error == "HTTP_WEATHER_REQUEST", "invalid key preflight");
    }
    request.key = std::string("a\0b", 3);
    Check(Execute(request).error == "HTTP_WEATHER_REQUEST", "embedded NUL rejected");
    request.key = std::string(257, 'a');
    Check(Execute(request).error == "HTTP_WEATHER_REQUEST", "long key rejected");
    request.key = "valid";
    for (const auto station : {"eddF", "ED", "EDDF&key=secret", "12AB"}) {
        request.station = station;
        Check(Execute(request).error == "HTTP_WEATHER_REQUEST", "invalid station preflight");
    }
}

#ifdef YAL_HTTP_TEST_WINHTTP
Result WinExecute(Request request = {}) {
    auto result = Execute(request); winfake::Join();
    Check(winfake::state.closed == 3, "all handles closed once");
    if (winfake::state.callback) Check(winfake::state.closingFinished, "closing callback drained");
    Check(result.error.find("SECRET") == std::string::npos, "fixed diagnostics");
    return result;
}
void WindowsController() {
    winfake::Reset(); auto result = WinExecute();
    Check(result.ok && result.submitted && result.status == 200 && result.body == "ok", "inline callback success");
    Check(winfake::state.host == "www.hoppie.nl" && winfake::state.method == "POST", "Hoppie endpoint/method");
    Check(winfake::state.headers.find("Accept-Encoding: identity") != std::string::npos, "identity requested");
    winfake::Reset(); winfake::state.asynchronous = true; winfake::state.ioPending = true;
    Check(WinExecute().ok, "async and IO_PENDING callbacks");
    for (const auto endpoint : {Endpoint::SiWeather, Endpoint::SiAcars}) {
        const auto limit = testing::BodyLimit(endpoint);
        for (const auto size : {limit, limit + 1}) {
            winfake::Reset(); winfake::state.body.assign(size, 'a');
            Request request; request.endpoint = endpoint; request.key = "KEY+&"; request.station = "EDDF";
            result = WinExecute(request);
            Check(size == limit ? result.ok && result.body.size() == limit :
                  !result.ok && result.body.empty() && result.error == "HTTP_BODY_LIMIT", "Windows exact/over cap");
            if (endpoint == Endpoint::SiWeather)
                Check(winfake::state.method == "GET" && winfake::state.path ==
                      "/api/mep/getWX?key=KEY%2B%26&icao=EDDF", "Windows weather encoding/GET");
        }
    }
    winfake::Reset(); winfake::state.encodings = {L"identity", L"gzip"};
    Check(WinExecute().error == "HTTP_ENCODING", "duplicate unsupported encoding");
    winfake::Reset(); winfake::state.status = 302; winfake::state.body = "SECRET";
    result = WinExecute(); Check(!result.ok && result.status == 302 && result.body.empty(), "redirect not accepted");
    winfake::Reset(); winfake::state.failOption = WINHTTP_OPTION_SECURITY_FLAGS;
    result = WinExecute(); Check(result.error == "HTTP_OPTION" && !result.submitted, "required option failure");
    winfake::Reset(); winfake::state.callbackFail = true;
    Check(WinExecute().error == "HTTP_CALLBACK", "callback setup failure");
    winfake::Reset(); winfake::state.sendFail = true;
    result = WinExecute(); Check(result.error == "HTTP_TRANSPORT" && result.submitted, "uncertain send conservative");
    winfake::Reset(); winfake::state.burst = true;
    Check(WinExecute().error == "HTTP_CALLBACK_SEQUENCE", "callback overflow fail closed");
    winfake::Reset(); winfake::state.pendingSend = true;
    Request request; request.cancelled = [] { return winfake::state.sent; };
    Check(WinExecute(request).error == "HTTP_CANCELLED", "pending send cancellation/late callback");
    winfake::Reset(); winfake::state.pendingRead = true;
    request.cancelled = [] { return winfake::state.readStarted; };
    Check(WinExecute(request).error == "HTTP_CANCELLED", "pending read buffer survives close");
    winfake::Reset(); winfake::state.pendingSend = true;
    request.cancelled = {}; request.deadline = Clock::now() + std::chrono::milliseconds(20);
    Check(WinExecute(request).error == "HTTP_EXPIRED", "deadline pending operation");
    winfake::Reset();
}
#elif defined(YAL_HTTP_TEST_CURL)
void CurlController() {
    curlfake::state = {}; auto result = Execute({});
    Check(result.ok && result.submitted && result.body == "ok", "curl successful complete body");
    Check(curlfake::state.cleanups == 1, "curl cleanup");
    for (const auto option : {CURLOPT_NOSIGNAL, CURLOPT_SSL_VERIFYPEER})
        Check(curlfake::state.numbers[option] == 1, "curl required flags");
    Check(curlfake::state.numbers[CURLOPT_SSL_VERIFYHOST] == 2, "curl host verification");
    Check(curlfake::state.numbers[CURLOPT_FOLLOWLOCATION] == 0, "curl no redirect");
    Check(curlfake::state.numbers[CURLOPT_BUFFERSIZE] == 16384, "curl chunk size");
    Check(curlfake::state.strings[CURLOPT_ACCEPT_ENCODING] == "identity", "curl identity requested");
    for (const auto endpoint : {Endpoint::SiAcars, Endpoint::SiWeather}) {
        const auto limit = testing::BodyLimit(endpoint);
        for (const auto size : {limit, limit + 1}) {
            curlfake::state = {}; curlfake::state.body.assign(size, 'x');
            Request request; request.endpoint = endpoint; request.key = "KEY+&"; request.station = "EDDF";
            result = Execute(request);
            Check(size == limit ? result.ok && result.body.size() == limit :
                  !result.ok && result.body.empty() && result.error == "HTTP_BODY_LIMIT", "curl exact/over cap");
            if (endpoint == Endpoint::SiWeather) {
                Check(curlfake::state.numbers[CURLOPT_HTTPGET] == 1, "curl weather GET");
                Check(curlfake::state.strings[CURLOPT_URL].find("key=KEY%2B%26&icao=EDDF") != std::string::npos,
                      "curl weather query");
            }
        }
    }
    curlfake::state = {}; curlfake::state.encoding = "gzip";
    Check(Execute({}).error == "HTTP_ENCODING", "curl unsupported encoding");
    curlfake::state = {}; curlfake::state.status = 403; curlfake::state.body = "SECRET";
    result = Execute({}); Check(!result.ok && result.status == 403 && result.body.empty(), "curl HTTP error discards body");
    curlfake::state = {}; curlfake::state.cancelInPerform = true;
    Request request; request.cancelled = [] { return curlfake::state.cancelNow; };
    Check(Execute(request).error == "HTTP_CANCELLED", "curl progress cancel");
    curlfake::state = {}; curlfake::state.outcome = CURLE_OPERATION_TIMEDOUT;
    Check(Execute({}).error == "HTTP_EXPIRED", "curl timeout");
    curlfake::state = {}; curlfake::state.features = CURL_VERSION_SSL;
    Check(Execute({}).error == "HTTP_ASYNC_DNS_REQUIRED" && curlfake::state.performs == 0, "require async DNS");
    curlfake::state = {}; curlfake::state.features = CURL_VERSION_ASYNCHDNS;
    Check(Execute({}).error == "HTTP_TLS_REQUIRED", "require TLS capability");
    curlfake::state = {}; curlfake::state.failInfo = true;
    Check(Execute({}).error == "HTTP_STATUS_QUERY", "checked getinfo");
    for (const auto option : {CURLOPT_URL, CURLOPT_NOSIGNAL, CURLOPT_SSL_VERIFYPEER, CURLOPT_SSL_VERIFYHOST,
            CURLOPT_FOLLOWLOCATION, CURLOPT_MAXREDIRS, CURLOPT_TIMEOUT_MS, CURLOPT_CONNECTTIMEOUT_MS, CURLOPT_ACCEPT_ENCODING,
            CURLOPT_HTTP_CONTENT_DECODING, CURLOPT_BUFFERSIZE, CURLOPT_USERAGENT, CURLOPT_WRITEFUNCTION,
            CURLOPT_WRITEDATA, CURLOPT_HEADERFUNCTION, CURLOPT_HEADERDATA, CURLOPT_NOPROGRESS,
            CURLOPT_XFERINFOFUNCTION, CURLOPT_XFERINFODATA, CURLOPT_POST, CURLOPT_POSTFIELDS,
            CURLOPT_POSTFIELDSIZE_LARGE}) {
        curlfake::state = {}; curlfake::state.failOption = option;
        result = Execute({});
        Check(result.error == "HTTP_OPTION" && !result.submitted && curlfake::state.performs == 0,
              "every required option failure blocks perform");
    }
    // Exercise multiplication overflow and header/body callbacks directly.
    Request local;
    yal::http::Transfer transfer{local, Clock::now() + std::chrono::seconds(1), {}, nullptr};
    yal::http::CurlContext context{transfer};
    char byte = 'x';
    Check(yal::http::WriteBody(&byte, std::numeric_limits<std::size_t>::max(), 2, &context) == 0 &&
          std::string(transfer.failure) == "HTTP_BODY_LIMIT", "curl size multiply overflow");
    yal::http::Transfer large{local, Clock::now() + std::chrono::seconds(1), {}, nullptr};
    yal::http::CurlContext largeContext{large};
    std::string largeChunk(32768, 'x');
    Check(yal::http::WriteBody(largeChunk.data(), 1, largeChunk.size(), &largeContext) == largeChunk.size() &&
          large.result.body.size() == largeChunk.size(), "oversized library callback bounded internally");
    std::string folded = " gzip\r\n";
    Check(yal::http::ReadHeader(folded.data(), 1, folded.size(), &largeContext) == 0 &&
          std::string(large.failure) == "HTTP_HEADERS", "folded header rejected");
}
#endif
} // namespace

int main() {
    try {
        PureAndPreflight();
#ifdef YAL_HTTP_TEST_WINHTTP
        WindowsController();
        std::cout << "WinHTTP scripted controller: ";
#elif defined(YAL_HTTP_TEST_CURL)
        CurlController();
        std::cout << "curl scripted backend: ";
#else
        std::cout << "native pure/preflight (no network): ";
#endif
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
