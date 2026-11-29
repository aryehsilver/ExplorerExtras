#include "UpdateCheck.h"

#include <winhttp.h>

#include <array>
#include <thread>
#include <vector>

#include "../core/Logging.h"
#include "../core/Paths.h"

namespace ee {
namespace {

constexpr wchar_t kApiHost[] = L"api.github.com";
constexpr wchar_t kLatestPath[] = L"/repos/aryehsilver/ExplorerExtras/releases/latest";
constexpr wchar_t kReleasePagePrefix[] = L"https://github.com/aryehsilver/ExplorerExtras/releases/tag/";

// GitHub's API refuses a request with no User-Agent.
constexpr wchar_t kUserAgent[] = L"ExplorerExtras";
constexpr wchar_t kHeaders[] =
    L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n";

// Nobody is waiting on this, but a dead connection should not keep a thread
// around for WinHTTP's default of half a minute per stage.
constexpr int kTimeoutMs = 15000;

// A release's description is in the answer, so it is not tiny, but it is
// nowhere near this.
constexpr size_t kMaxAnswerBytes = 1 << 20;

using Version = std::array<unsigned, 4>;

class Handle {
public:
    explicit Handle(HINTERNET handle) : handle_(handle) {}
    ~Handle() {
        if (handle_) WinHttpCloseHandle(handle_);
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    HINTERNET get() const { return handle_; }
    explicit operator bool() const { return handle_ != nullptr; }

private:
    HINTERNET handle_;
};

bool RunningVersion(Version* version) {
    const std::wstring& exe = ExecutablePath();
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(exe.c_str(), &ignored);
    if (size == 0) return false;
    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(exe.c_str(), 0, size, data.data())) return false;
    VS_FIXEDFILEINFO* info = nullptr;
    UINT length = 0;
    if (!VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &length) || !info) {
        return false;
    }
    *version = {HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS),
                HIWORD(info->dwFileVersionLS), LOWORD(info->dwFileVersionLS)};
    return true;
}

// "v0.5.6" or "0.5.6", up to four numbers. Anything else is not a version, and
// so is never taken for a newer one.
bool ParseVersion(const std::string& tag, Version* version) {
    *version = {};
    size_t at = (!tag.empty() && (tag[0] == 'v' || tag[0] == 'V')) ? 1 : 0;
    for (size_t part = 0; part < version->size(); ++part) {
        if (at >= tag.size() || tag[at] < '0' || tag[at] > '9') return false;
        unsigned value = 0;
        while (at < tag.size() && tag[at] >= '0' && tag[at] <= '9') {
            value = value * 10 + static_cast<unsigned>(tag[at] - '0');
            if (value > 0xFFFF) return false;
            ++at;
        }
        (*version)[part] = value;
        if (at == tag.size()) return true;
        if (tag[at] != '.') return false;
        ++at;
    }
    return false;  // a fifth number
}

// The value of "tag_name" in GitHub's answer. A JSON parser for one field
// would be most of this file, and a tag has nothing in it to unescape; a tag
// that did would fail ParseVersion anyway.
std::string TagName(const std::string& json) {
    const std::string key = "\"tag_name\"";
    size_t at = json.find(key);
    if (at == std::string::npos) return {};
    at = json.find_first_not_of(" \t\r\n", at + key.size());
    if (at == std::string::npos || json[at] != ':') return {};
    at = json.find_first_not_of(" \t\r\n", at + 1);
    if (at == std::string::npos || json[at] != '"') return {};
    const size_t end = json.find('"', at + 1);
    if (end == std::string::npos) return {};
    return json.substr(at + 1, end - at - 1);
}

// False with the reason in |error| when GitHub could not be asked at all.
bool FetchLatest(std::string* body, DWORD* status, DWORD* error) {
    const auto fail = [error] {
        *error = GetLastError();
        return false;
    };

    const Handle session(WinHttpOpen(kUserAgent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) return fail();
    WinHttpSetTimeouts(session.get(), kTimeoutMs, kTimeoutMs, kTimeoutMs, kTimeoutMs);

    const Handle connection(WinHttpConnect(session.get(), kApiHost, INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connection) return fail();

    const Handle request(WinHttpOpenRequest(connection.get(), L"GET", kLatestPath, nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                            WINHTTP_FLAG_SECURE));
    if (!request) return fail();

    if (!WinHttpSendRequest(request.get(), kHeaders, static_cast<DWORD>(-1L),
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.get(), nullptr)) {
        return fail();
    }

    DWORD size = sizeof(*status);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, status, &size,
                             WINHTTP_NO_HEADER_INDEX)) {
        return fail();
    }

    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.get(), &available)) {
            return fail();
        }
        if (available == 0) return true;
        if (body->size() + available > kMaxAnswerBytes) return true;  // tag_name is near the top
        const size_t start = body->size();
        body->resize(start + available);
        DWORD read = 0;
        if (!WinHttpReadData(request.get(), body->data() + start, available, &read)) {
            return fail();
        }
        body->resize(start + read);
    }
}

void Check(HWND window, UINT message) {
    Version running{};
    if (!RunningVersion(&running)) {
        EE_WARN(L"update check: this copy has no version to compare, gle=%lu", GetLastError());
        return;
    }

    std::string body;
    DWORD status = 0;
    DWORD error = 0;
    if (!FetchLatest(&body, &status, &error)) {
        EE_INFO(L"update check: GitHub could not be reached, error %lu", error);
        return;
    }
    if (status != 200) {
        EE_INFO(L"update check: GitHub answered %lu", status);
        return;
    }

    const std::string tag = TagName(body);
    Version latest{};
    if (!ParseVersion(tag, &latest)) {
        EE_INFO(L"update check: the latest release has no version in its tag");
        return;
    }
    // ASCII by now: ParseVersion takes nothing but a 'v', digits and dots.
    const std::wstring wide_tag(tag.begin(), tag.end());

    if (latest <= running) {
        EE_INFO(L"update check: up to date (%u.%u.%u; the latest release is %s)", running[0],
                running[1], running[2], wide_tag.c_str());
        return;
    }
    EE_INFO(L"update check: %s is out; this is %u.%u.%u", wide_tag.c_str(), running[0], running[1],
            running[2]);
    auto* payload = new std::wstring(wide_tag);
    if (!PostMessageW(window, message, 0, reinterpret_cast<LPARAM>(payload))) delete payload;
}

}  // namespace

std::wstring ReleasePage(const std::wstring& tag) {
    return kReleasePagePrefix + tag;
}

void CheckForUpdateAsync(HWND window, UINT message) {
    // Detached: it touches nothing of ours but the window it posts to, and a
    // post to a window that has since gone simply fails.
    std::thread([window, message] { Check(window, message); }).detach();
}

}  // namespace ee
