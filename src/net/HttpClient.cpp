#include "net/HttpClient.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>

#include <cwchar>

namespace net {

namespace {

std::wstring widen(const std::string& text) {
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0);
    std::wstring out((size_t)size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), out.data(), size);
    return out;
}

std::string narrow(const std::wstring& text) {
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string out((size_t)size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), out.data(), size, nullptr, nullptr);
    return out;
}

void parseCookies(const std::wstring& raw, std::vector<std::pair<std::string, std::string>>* out) {
    size_t offset = 0;
    while (offset < raw.size()) {
        size_t end = raw.find(L"\r\n", offset);
        if (end == std::wstring::npos) end = raw.size();
        std::wstring line = raw.substr(offset, end - offset);
        offset = end + 2;
        constexpr const wchar_t kPrefix[] = L"Set-Cookie:";
        if (line.size() <= 11 || _wcsnicmp(line.c_str(), kPrefix, 11) != 0) continue;
        line = line.substr(11);
        const size_t semicolon = line.find(L';');
        if (semicolon != std::wstring::npos) line.resize(semicolon);
        const size_t equals = line.find(L'=');
        if (equals == std::wstring::npos) continue;
        std::string name = narrow(line.substr(0, equals));
        std::string value = narrow(line.substr(equals + 1));
        if (!name.empty() && !value.empty()) out->emplace_back(std::move(name), std::move(value));
    }
}

struct Handles {
    HINTERNET session = nullptr;
    HINTERNET connection = nullptr;
    HINTERNET request = nullptr;
    ~Handles() {
        if (request) WinHttpCloseHandle(request);
        if (connection) WinHttpCloseHandle(connection);
        if (session) WinHttpCloseHandle(session);
    }
};

}  // namespace

std::string urlEncode(const std::string& value) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : value) {
        const bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                                (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
        if (unreserved) out.push_back((char)c);
        else { out.push_back('%'); out.push_back(hex[c >> 4]); out.push_back(hex[c & 15]); }
    }
    return out;
}

bool httpGet(const std::string& url,
             const std::vector<std::pair<std::string, std::string>>& headers,
             HttpResponse* response, std::string* error, size_t maxBytes) {
    if (response == nullptr) return false;
    const auto fail = [&](std::string message) {
        if (error != nullptr) *error = std::move(message);
        return false;
    };
    response->status = 0;
    response->body.clear();
    response->setCookies.clear();

    const std::wstring wideUrl = widen(url);
    if (wideUrl.empty()) return fail("URL 为空");

    URL_COMPONENTS components{};
    components.dwStructSize = sizeof(components);
    wchar_t host[256] = {};
    wchar_t path[4096] = {};
    components.lpszHostName = host;
    components.dwHostNameLength = 256;
    components.lpszUrlPath = path;
    components.dwUrlPathLength = 4096;
    if (!WinHttpCrackUrl(wideUrl.c_str(), (DWORD)wideUrl.size(), 0, &components)) return fail("URL 解析失败");

    Handles h;
    h.session = WinHttpOpen(L"bilimusic-cpp/0.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!h.session) return fail("WinHttpOpen 失败");
    WinHttpSetTimeouts(h.session, 10000, 10000, 20000, 20000);
    h.connection = WinHttpConnect(h.session, host, components.nPort, 0);
    if (!h.connection) return fail("连接失败");
    const DWORD flags = components.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    h.request = WinHttpOpenRequest(h.connection, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                   WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!h.request) return fail("创建请求失败");

    std::wstring headerBlock;
    for (const auto& [name, value] : headers) {
        if (!value.empty()) headerBlock += widen(name) + L": " + widen(value) + L"\r\n";
    }
    if (!headerBlock.empty()) {
        WinHttpAddRequestHeaders(h.request, headerBlock.c_str(), (DWORD)-1L,
                                 WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }
    if (!WinHttpSendRequest(h.request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
        return fail("发送请求失败（错误码 " + std::to_string(GetLastError()) + "）");
    }
    if (!WinHttpReceiveResponse(h.request, nullptr)) return fail("接收响应失败");

    DWORD status = 0, size = sizeof(status);
    WinHttpQueryHeaders(h.request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
    response->status = (int)status;

    size = 0;
    WinHttpQueryHeaders(h.request, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX,
                        WINHTTP_NO_OUTPUT_BUFFER, &size, WINHTTP_NO_HEADER_INDEX);
    if (size > 0) {
        std::wstring raw(size / sizeof(wchar_t), L'\0');
        if (WinHttpQueryHeaders(h.request, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX,
                                raw.data(), &size, WINHTTP_NO_HEADER_INDEX)) {
            parseCookies(raw, &response->setCookies);
        }
    }

    while (true) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(h.request, &available) || available == 0) break;
        std::string chunk(available, '\0');
        DWORD read = 0;
        if (!WinHttpReadData(h.request, chunk.data(), available, &read) || read == 0) break;
        chunk.resize(read);
        response->body += chunk;
        if (maxBytes > 0 && response->body.size() >= maxBytes) break;
    }
    return true;
}

bool resolveRedirects(const std::string& url, std::string* finalUrl, std::string* body,
                      std::string* error, int maxHops) {
    if (finalUrl != nullptr) finalUrl->clear();
    if (body != nullptr) body->clear();
    const auto fail = [&](std::string message) {
        if (error != nullptr) *error = std::move(message);
        return false;
    };
    std::string current = url;
    for (int hop = 0; hop <= maxHops; ++hop) {
        const std::wstring wideUrl = widen(current);
        if (wideUrl.empty()) return fail("URL 为空");
        URL_COMPONENTS components{};
        components.dwStructSize = sizeof(components);
        wchar_t host[256] = {};
        wchar_t path[4096] = {};
        wchar_t extra[2048] = {};
        components.lpszHostName = host;
        components.dwHostNameLength = 256;
        components.lpszUrlPath = path;
        components.dwUrlPathLength = 4096;
        components.lpszExtraInfo = extra;
        components.dwExtraInfoLength = 2048;
        if (!WinHttpCrackUrl(wideUrl.c_str(), (DWORD)wideUrl.size(), 0, &components)) return fail("URL 解析失败");

        Handles h;
        h.session = WinHttpOpen(L"bilimusic-cpp/0.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!h.session) return fail("WinHttpOpen 失败");
        DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(h.session, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
        WinHttpSetTimeouts(h.session, 8000, 8000, 15000, 15000);
        h.connection = WinHttpConnect(h.session, host, components.nPort, 0);
        if (!h.connection) return fail("连接失败");
        const DWORD flags = components.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
        std::wstring requestPath = path;
        if (components.dwExtraInfoLength > 0) requestPath += extra;
        h.request = WinHttpOpenRequest(h.connection, L"GET", requestPath.c_str(), nullptr, WINHTTP_NO_REFERER,
                                       WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (!h.request) return fail("创建请求失败");
        if (!WinHttpSendRequest(h.request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
            return fail("发送请求失败（错误码 " + std::to_string(GetLastError()) + "）");
        }
        if (!WinHttpReceiveResponse(h.request, nullptr)) return fail("接收响应失败");

        DWORD status = 0, size = sizeof(status);
        WinHttpQueryHeaders(h.request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
        const bool redirect = status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
        if (redirect) {
            DWORD locationBytes = 0;
            WinHttpQueryHeaders(h.request, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                                WINHTTP_NO_OUTPUT_BUFFER, &locationBytes, WINHTTP_NO_HEADER_INDEX);
            if (locationBytes == 0) return fail("短链没有返回跳转地址");
            std::wstring location(locationBytes / sizeof(wchar_t) + 1, L'\0');
            if (!WinHttpQueryHeaders(h.request, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                                     location.data(), &locationBytes, WINHTTP_NO_HEADER_INDEX)) {
                return fail("读取跳转地址失败");
            }
            while (!location.empty() && location.back() == L'\0') location.pop_back();
            const std::string next = narrow(location);
            if (next.empty()) return fail("短链没有返回跳转地址");
            if (next.rfind("http://", 0) == 0 || next.rfind("https://", 0) == 0) {
                current = next;
            } else {
                const std::string scheme = components.nScheme == INTERNET_SCHEME_HTTPS ? "https" : "http";
                if (next.rfind("//", 0) == 0) {
                    current = scheme + ":" + next;
                } else if (next.rfind("/", 0) == 0) {
                    current = scheme + "://" + narrow(host) + next;
                } else {
                    std::string base = narrow(path);
                    const size_t slash = base.rfind('/');
                    base = slash == std::string::npos ? "/" : base.substr(0, slash + 1);
                    current = scheme + "://" + narrow(host) + base + next;
                }
            }
            if (hop == maxHops) return fail("短链重定向次数过多");
            continue;
        }
        if (finalUrl != nullptr) *finalUrl = current;
        if (body != nullptr && status == 200) {
            const size_t limit = 128u * 1024u;
            while (body->size() < limit) {
                DWORD available = 0;
                if (!WinHttpQueryDataAvailable(h.request, &available) || available == 0) break;
                if (available > limit - body->size()) available = (DWORD)(limit - body->size());
                std::string chunk(available, '\0');
                DWORD read = 0;
                if (!WinHttpReadData(h.request, chunk.data(), available, &read) || read == 0) break;
                chunk.resize(read);
                *body += chunk;
            }
        }
        return true;
    }
    return fail("短链重定向次数过多");
}

}  // namespace net
