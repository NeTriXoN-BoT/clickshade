#include "update_check.h"

#include <winhttp.h>
#include <cstring>
#include <mutex>
#include <thread>

namespace clickshade {
namespace {
constexpr wchar_t kHost[] = L"api.github.com";
constexpr wchar_t kPath[] = L"/repos/NeTriXoN-BoT/clickshade/releases/latest";
constexpr std::size_t kMaximumAnswer = 512 * 1024;

// winhttp.dll is loaded for a check and unloaded after it, so a ClickShade
// that never checks for updates never loads any networking code of its own.
struct HttpApi {
    HMODULE library = LoadLibraryExW(L"winhttp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    decltype(&WinHttpOpen) open = nullptr;
    decltype(&WinHttpSetTimeouts) setTimeouts = nullptr;
    decltype(&WinHttpConnect) connect = nullptr;
    decltype(&WinHttpOpenRequest) openRequest = nullptr;
    decltype(&WinHttpSetOption) setOption = nullptr;
    decltype(&WinHttpSendRequest) send = nullptr;
    decltype(&WinHttpReceiveResponse) receive = nullptr;
    decltype(&WinHttpQueryHeaders) queryHeaders = nullptr;
    decltype(&WinHttpReadData) read = nullptr;
    decltype(&WinHttpCloseHandle) close = nullptr;

    HttpApi() {
        ready_ = library && Find("WinHttpOpen", open) && Find("WinHttpSetTimeouts", setTimeouts) &&
                 Find("WinHttpConnect", connect) && Find("WinHttpOpenRequest", openRequest) &&
                 Find("WinHttpSetOption", setOption) && Find("WinHttpSendRequest", send) &&
                 Find("WinHttpReceiveResponse", receive) && Find("WinHttpQueryHeaders", queryHeaders) &&
                 Find("WinHttpReadData", read) && Find("WinHttpCloseHandle", close);
    }
    ~HttpApi() { if (library) FreeLibrary(library); }
    HttpApi(const HttpApi&) = delete;
    HttpApi& operator=(const HttpApi&) = delete;
    explicit operator bool() const noexcept { return ready_; }

private:
    bool ready_ = false;
    template <typename Function> bool Find(const char* name, Function& target) const noexcept {
        const FARPROC address = GetProcAddress(library, name);
        static_assert(sizeof(address) == sizeof(target), "Windows function pointer size");
        std::memcpy(&target, &address, sizeof(address));
        return address != nullptr;
    }
};

struct HttpHandle {
    const HttpApi& api;
    HINTERNET value;
    HttpHandle(const HttpApi& source, HINTERNET handle) : api(source), value(handle) {}
    ~HttpHandle() { if (value) api.close(value); }
    HttpHandle(const HttpHandle&) = delete;
    HttpHandle& operator=(const HttpHandle&) = delete;
};

UpdateAnswer AskGitHub() {
    const HttpApi api;
    if (!api) return {};
    // GitHub requires a program name. No version, settings or identifier is sent.
    HttpHandle session(api, api.open(L"ClickShade", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.value) return {};
    api.setTimeouts(session.value, 10000, 10000, 10000, 10000);
    HttpHandle connection(api, api.connect(session.value, kHost, INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connection.value) return {};
    HttpHandle request(api, api.openRequest(connection.value, L"GET", kPath, nullptr, WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!request.value) return {};
    // Neither cookies nor the Windows sign-in ever go out, and an answer that
    // points to another address is not followed.
    DWORD off = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION | WINHTTP_DISABLE_REDIRECTS;
    if (!api.setOption(request.value, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off))) return {};
    if (!api.send(request.value, L"Accept: application/vnd.github+json\r\n", static_cast<DWORD>(-1),
                  WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !api.receive(request.value, nullptr)) return {};
    DWORD status = 0, size = sizeof(status);
    if (!api.queryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                          WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX) || status != 200) return {};
    std::string body;
    char buffer[8192];
    for (;;) {
        DWORD count = 0;
        if (!api.read(request.value, buffer, sizeof(buffer), &count)) return {};
        if (!count) break;
        if (body.size() + count > kMaximumAnswer) return {};
        body.append(buffer, count);
    }
    const std::string tag = ReleaseTag(body);
    VersionNumber version{};
    if (!ParseVersion(std::wstring(tag.begin(), tag.end()), version)) return {};
    return {true, VersionText(version)};
}
} // namespace

unsigned UnixTime() noexcept {
    FILETIME time{};
    GetSystemTimeAsFileTime(&time);
    const unsigned long long ticks = (static_cast<unsigned long long>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
    return static_cast<unsigned>(ticks / 10000000ull - 11644473600ull);
}

struct UpdateChecker::State {
    std::mutex mutex;
    bool busy = false;
    UpdateAnswer answer;
};

bool UpdateChecker::Start(HWND window, UINT message) {
    if (!state_) state_ = std::make_shared<State>();
    const auto state = state_;
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (state->busy) return false;
        state->busy = true;
        state->answer = {};
    }
    try {
        // Detached: quitting never waits for a slow connection. The thread
        // only touches the shared state it keeps alive.
        std::thread([state, window, message] {
            UpdateAnswer answer;
            try { answer = AskGitHub(); } catch (...) {}
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                state->answer = std::move(answer);
                state->busy = false;
            }
            PostMessageW(window, message, 0, 0);
        }).detach();
    } catch (...) {
        std::lock_guard<std::mutex> lock(state->mutex);
        state->busy = false;
        return false;
    }
    return true;
}

bool UpdateChecker::Busy() const {
    if (!state_) return false;
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->busy;
}

UpdateAnswer UpdateChecker::Answer() const {
    if (!state_) return {};
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->answer;
}

} // namespace clickshade
