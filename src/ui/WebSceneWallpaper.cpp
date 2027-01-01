#include "ui/WebSceneWallpaper.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <objbase.h>

#include <GLFW/glfw3.h>
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#include "WebView2.h"

#include <stb_image.h>
#include <nlohmann/json.hpp>

#include "util/AppLog.h"

namespace Ui {
namespace {

namespace fs = std::filesystem;

std::wstring utf8ToWideLocal(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0);
    if (size <= 0) return {};
    std::wstring out((size_t)size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), out.data(), size);
    return out;
}

std::string wideToUtf8Local(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0,
                                         nullptr, nullptr);
    if (size <= 0) return {};
    std::string out((size_t)size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), out.data(), size, nullptr,
                        nullptr);
    return out;
}

std::wstring exeDirectoryW() {
    wchar_t buffer[4096] = {};
    const DWORD n = GetModuleFileNameW(nullptr, buffer, 4096);
    if (n == 0) return {};
    return fs::path(std::wstring(buffer, n)).parent_path().wstring();
}

std::string base64Decode(const std::string& input) {
    static const int table[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
        -1,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
    };
    std::string out;
    out.reserve(input.size() * 3 / 4);
    int val = 0;
    int bits = 0;
    for (unsigned char c : input) {
        if (c == '=') break;
        const int d = table[c];
        if (d < 0) continue;
        val = (val << 6) | d;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back((char)((val >> bits) & 0xFF));
        }
    }
    return out;
}

std::string urlDecode(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size() &&
            std::isxdigit((unsigned char)text[i + 1]) && std::isxdigit((unsigned char)text[i + 2])) {
            auto hex = [](char c) { return (c >= '0' && c <= '9') ? c - '0' : (std::tolower((unsigned char)c) - 'a' + 10); };
            out.push_back((char)((hex(text[i + 1]) << 4) | hex(text[i + 2])));
            i += 2;
        } else {
            out.push_back(text[i]);
        }
    }
    return out;
}

std::string mimeForExtension(const std::string& extRaw) {
    std::string ext = extRaw;
    for (char& c : ext) c = (char)std::tolower((unsigned char)c);
    if (ext == ".html" || ext == ".htm") return "text/html; charset=utf-8";
    if (ext == ".js" || ext == ".mjs") return "application/javascript; charset=utf-8";
    if (ext == ".json") return "application/json; charset=utf-8";
    if (ext == ".css") return "text/css; charset=utf-8";
    if (ext == ".png") return "image/png";
    if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
    if (ext == ".gif") return "image/gif";
    if (ext == ".webp") return "image/webp";
    if (ext == ".svg") return "image/svg+xml";
    if (ext == ".mp4" || ext == ".m4v") return "video/mp4";
    if (ext == ".webm") return "video/webm";
    if (ext == ".mp3") return "audio/mpeg";
    if (ext == ".ogg" || ext == ".oga") return "audio/ogg";
    if (ext == ".wav") return "audio/wav";
    if (ext == ".ttf") return "font/ttf";
    if (ext == ".woff") return "font/woff";
    if (ext == ".woff2") return "font/woff2";
    return "application/octet-stream";
}

bool sendAll(SOCKET sock, const char* data, size_t size) {
    size_t sent = 0;
    while (sent < size) {
        const int n = ::send(sock, data + sent, (int)std::min<size_t>(size - sent, 1u << 20), 0);
        if (n <= 0) return false;
        sent += (size_t)n;
    }
    return true;
}

struct HttpServer {
    SOCKET listenSock = INVALID_SOCKET;
    std::thread worker;
    std::atomic<bool> stop{false};
    std::string appDir;
    std::string wallpaperDir;
    int port = 0;
    bool wsaStarted = false;
};

void sendSimple(SOCKET sock, int code, const char* status, const std::string& type,
                const std::string& body, bool headOnly) {
    std::string out = "HTTP/1.1 " + std::to_string(code) + " " + status + "\r\n";
    out += "Content-Type: " + type + "\r\n";
    out += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    out += "Cache-Control: no-store\r\nConnection: close\r\n\r\n";
    if (!headOnly) out += body;
    sendAll(sock, out.data(), out.size());
}

void serveDiskFile(SOCKET sock, const fs::path& file, bool headOnly) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        sendSimple(sock, 404, "Not Found", "text/plain", "not found", headOnly);
        return;
    }
    in.seekg(0, std::ios::end);
    const std::streamoff length = in.tellg();
    in.seekg(0, std::ios::beg);
    const std::string type = mimeForExtension(wideToUtf8Local(file.extension().wstring()));
    std::string header = "HTTP/1.1 200 OK\r\nContent-Type: " + type + "\r\n";
    header += "Content-Length: " + std::to_string((long long)length) + "\r\n";
    header += "Cache-Control: no-store\r\nConnection: close\r\n\r\n";
    if (!sendAll(sock, header.data(), header.size()) || headOnly) return;
    char buffer[65536];
    while (in) {
        in.read(buffer, (std::streamsize)sizeof(buffer));
        const std::streamsize got = in.gcount();
        if (got <= 0) break;
        if (!sendAll(sock, buffer, (size_t)got)) break;
    }
}

bool safeRelativePath(const std::string& rel, fs::path* out) {
    if (rel.empty()) { *out = fs::path(L"index.html"); return true; }
    fs::path p(utf8ToWideLocal(rel));
    if (p.is_absolute()) return false;
    for (const fs::path& part : p) {
        const std::wstring name = part.wstring();
        if (name == L".." || name == L".") return false;
        if (name.find(L':') != std::wstring::npos) return false;
    }
    *out = p;
    return true;
}

void handleHttpClient(HttpServer& server, SOCKET client) {
    std::string request;
    char buffer[4096];
    while (request.find("\r\n\r\n") == std::string::npos && request.size() < 32768) {
        const int n = ::recv(client, buffer, (int)sizeof(buffer), 0);
        if (n <= 0) break;
        request.append(buffer, (size_t)n);
    }
    const size_t lineEnd = request.find("\r\n");
    if (lineEnd == std::string::npos) return;
    const std::string line = request.substr(0, lineEnd);
    const size_t sp1 = line.find(' ');
    const size_t sp2 = (sp1 == std::string::npos) ? std::string::npos : line.find(' ', sp1 + 1);
    if (sp1 == std::string::npos || sp2 == std::string::npos) return;
    const std::string method = line.substr(0, sp1);
    const bool headOnly = method == "HEAD";
    if (method != "GET" && !headOnly) {
        sendSimple(client, 405, "Method Not Allowed", "text/plain", "method not allowed", false);
        return;
    }
    std::string target = line.substr(sp1 + 1, sp2 - sp1 - 1);
    const size_t queryPos = target.find('?');
    if (queryPos != std::string::npos) target.resize(queryPos);
    target = urlDecode(target);
    if (target == "/" || target == "/app" || target == "/app/") {
        target = "/app/index.html";
    }
    fs::path base;
    std::string rel;
    if (target.rfind("/app/", 0) == 0) {
        base = fs::path(utf8ToWideLocal(server.appDir));
        rel = target.substr(5);
    } else if (target.rfind("/wallpaper/", 0) == 0) {
        base = fs::path(utf8ToWideLocal(server.wallpaperDir));
        rel = target.substr(11);
    } else {
        sendSimple(client, 404, "Not Found", "text/plain", "not found", headOnly);
        return;
    }
    fs::path relative;
    if (!safeRelativePath(rel, &relative)) {
        sendSimple(client, 403, "Forbidden", "text/plain", "forbidden", headOnly);
        return;
    }
    const fs::path file = base / relative;
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) {
        sendSimple(client, 404, "Not Found", "text/plain", "not found", headOnly);
        return;
    }
    serveDiskFile(client, file, headOnly);
}

void serverLoop(HttpServer* server) {
    while (!server->stop.load()) {
        fd_set readSet;
        FD_ZERO(&readSet);
        FD_SET(server->listenSock, &readSet);
        timeval timeout{};
        timeout.tv_usec = 200000;
        const int ready = ::select(0, &readSet, nullptr, nullptr, &timeout);
        if (ready <= 0) continue;
        SOCKET client = ::accept(server->listenSock, nullptr, nullptr);
        if (client == INVALID_SOCKET) continue;
        handleHttpClient(*server, client);
        ::closesocket(client);
    }
}

bool startHttpServer(HttpServer& server, const std::string& appDir,
                     const std::string& wallpaperDir) {
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
    server.wsaStarted = true;
    server.appDir = appDir;
    server.wallpaperDir = wallpaperDir;
    server.listenSock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (server.listenSock == INVALID_SOCKET) return false;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(server.listenSock, (sockaddr*)&addr, (int)sizeof(addr)) != 0) return false;
    if (::listen(server.listenSock, 32) != 0) return false;
    int addrLen = (int)sizeof(addr);
    if (getsockname(server.listenSock, (sockaddr*)&addr, &addrLen) != 0) return false;
    server.port = (int)ntohs(addr.sin_port);
    server.stop.store(false);
    server.worker = std::thread(serverLoop, &server);
    return true;
}

void stopHttpServer(HttpServer& server) {
    server.stop.store(true);
    if (server.listenSock != INVALID_SOCKET) {
        ::closesocket(server.listenSock);
        server.listenSock = INVALID_SOCKET;
    }
    if (server.worker.joinable()) server.worker.join();
    if (server.wsaStarted) {
        WSACleanup();
        server.wsaStarted = false;
    }
}

// ------------------------- WebView2 + CDP 抓帧 -------------------------

struct State {
    bool active = false;
    bool comInitialized = false;
    HMODULE loader = nullptr;
    HRESULT (STDMETHODCALLTYPE* createEnv)(PCWSTR, PCWSTR, ICoreWebView2EnvironmentOptions*,
        ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*) = nullptr;
    std::string projectDir;
    HttpServer server;
    HWND hostWnd = nullptr;
    HWND mainWnd = nullptr;
    ICoreWebView2Environment* env = nullptr;
    ICoreWebView2Controller* controller = nullptr;
    ICoreWebView2* webview = nullptr;
    bool controllerReady = false;
    bool screencastStarted = false;
    uint64_t startTick = 0;
    uint64_t navTick = 0;
    std::wstring url;
    std::mutex frameMutex;
    std::vector<unsigned char> latestRgba;
    std::vector<unsigned char> uploadScratch;
    int frameW = 0;
    int frameH = 0;
    uint64_t frameSeq = 0;
    uint64_t frameCount = 0;
    uint64_t firstFrameTick = 0;
    uint64_t lastLogTick = 0;
    uint64_t totalDecodeMs = 0;
    uint64_t lastJpegBytes = 0;
    std::vector<uint64_t> frameTicks;
    GLuint texture = 0;
    int texW = 0;
    int texH = 0;
    uint64_t uploadedSeq = 0;
    bool visible = true;
};

State& state() {
    static State s;
    return s;
}

std::string hrText(HRESULT hr) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "0x%08lX", (unsigned long)hr);
    return std::string(buf);
}

// MinGW 没有 WebView2.h 的 __uuidof 特化：用 IIDFromString 生成接口 GUID。
IID iidOf(const wchar_t* text) {
    IID g{};
    std::wstring braced = text;
    if (!braced.empty() && braced.front() != L'{') braced = L"{" + braced + L"}";
    if (FAILED(IIDFromString(braced.c_str(), &g))) std::memset(&g, 0, sizeof(g));
    return g;
}

template <typename Interface, typename Impl>
class ComBase : public Interface {
public:
    explicit ComBase(const IID& iid) : iid_(iid) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (ppvObject == nullptr) return E_POINTER;
        if (riid == iid_ || riid == __uuidof(IUnknown)) {
            *ppvObject = static_cast<Interface*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refCount_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG count = --refCount_;
        if (count == 0) delete static_cast<Impl*>(this);
        return count;
    }

private:
    IID iid_;
    ULONG refCount_ = 1;
};

class EnvOptions : public ICoreWebView2EnvironmentOptions {
public:
    std::wstring args =
        L"--disable-features=CalculateNativeWinOcclusion --disable-background-timer-throttling "
        L"--disable-renderer-backgrounding --disable-backgrounding-occluded-windows --mute-audio "
        L"--autoplay-policy=no-user-gesture-required";
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (ppvObject == nullptr) return E_POINTER;
        static const IID kIid = iidOf(L"2fde08a8-1e9a-4766-8c05-95a9ceb9d1c5");
        if (riid == kIid || riid == __uuidof(IUnknown)) {
            *ppvObject = static_cast<ICoreWebView2EnvironmentOptions*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refCount_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG count = --refCount_;
        if (count == 0) delete this;
        return count;
    }
    static LPWSTR duplicate(const std::wstring& text) {
        const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
        auto* p = (LPWSTR)CoTaskMemAlloc(bytes);
        if (p != nullptr) std::memcpy(p, text.c_str(), bytes);
        return p;
    }
    HRESULT STDMETHODCALLTYPE get_AdditionalBrowserArguments(LPWSTR* value) override {
        if (value == nullptr) return E_POINTER;
        *value = duplicate(args);
        return *value != nullptr ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE put_AdditionalBrowserArguments(LPCWSTR value) override {
        args = value != nullptr ? value : L"";
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_Language(LPWSTR* value) override {
        if (value == nullptr) return E_POINTER;
        *value = duplicate(L"");
        return *value != nullptr ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE put_Language(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE get_TargetCompatibleBrowserVersion(LPWSTR* value) override {
        if (value == nullptr) return E_POINTER;
        *value = duplicate(L"159.0.4402.78");
        return *value != nullptr ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE put_TargetCompatibleBrowserVersion(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE get_AllowSingleSignOnUsingOSPrimaryAccount(BOOL* allow) override {
        if (allow == nullptr) return E_POINTER;
        *allow = FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE put_AllowSingleSignOnUsingOSPrimaryAccount(BOOL) override {
        return S_OK;
    }

private:
    ULONG refCount_ = 1;
};

class CallCompletedHandler
    : public ComBase<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler,
                     CallCompletedHandler> {
public:
    explicit CallCompletedHandler(State*)
        : ComBase(iidOf(L"5c4889f0-5ef6-4c5a-952c-d8f1b92d0574")) {}
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT, LPCWSTR) override { return S_OK; }
};

class ControllerCompletedHandler;

class ControllerCompletedHandler
    : public ComBase<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler,
                     ControllerCompletedHandler> {
public:
    explicit ControllerCompletedHandler(State* st)
        : ComBase(iidOf(L"6c4819f3-c9b7-4260-8127-c9f5bde7f68c")), st_(st) {}
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, ICoreWebView2Controller* controller) override;

private:
    State* st_;
};

class EnvCompletedHandler
    : public ComBase<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler,
                     EnvCompletedHandler> {
public:
    explicit EnvCompletedHandler(State* st)
        : ComBase(iidOf(L"4e8a3389-c9d8-4bd2-b6b5-124fee6cc14d")), st_(st) {}
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, ICoreWebView2Environment* env) override;

private:
    State* st_;
};

class DevToolsEventHandler
    : public ComBase<ICoreWebView2DevToolsProtocolEventReceivedEventHandler,
                     DevToolsEventHandler> {
public:
    explicit DevToolsEventHandler(State* st)
        : ComBase(iidOf(L"e2fda4be-5456-406c-a261-3d452138362c")), st_(st) {}
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* sender,
                                     ICoreWebView2DevToolsProtocolEventReceivedEventArgs* args) override;

private:
    State* st_;
};

HRESULT ControllerCompletedHandler::Invoke(HRESULT result, ICoreWebView2Controller* controller) {
    State& st = *st_;
    if (FAILED(result) || controller == nullptr) {
        AppLog::warn("WeProto", "WebView2 控制器创建失败 HRESULT=" + hrText(result));
        return S_OK;
    }
    controller->AddRef();
    st.controller = controller;
    if (FAILED(controller->get_CoreWebView2(&st.webview)) || st.webview == nullptr) {
        AppLog::warn("WeProto", "无法取得 ICoreWebView2");
        return S_OK;
    }
    RECT rc{};
    GetClientRect(st.hostWnd, &rc);
    controller->put_Bounds(rc);
    controller->put_IsVisible(st.visible ? TRUE : FALSE);
    ICoreWebView2Settings* settings = nullptr;
    if (SUCCEEDED(st.webview->get_Settings(&settings)) && settings != nullptr) {
        settings->put_AreDefaultContextMenusEnabled(FALSE);
        settings->put_IsStatusBarEnabled(FALSE);
        settings->put_AreDefaultScriptDialogsEnabled(FALSE);
        settings->Release();
    }
    st.controllerReady = true;
    st.navTick = GetTickCount64();
    AppLog::info("WeProto", "WebView2 控制器就绪，导航到 " + wideToUtf8Local(st.url));
    st.webview->Navigate(st.url.c_str());
    return S_OK;
}

HRESULT EnvCompletedHandler::Invoke(HRESULT result, ICoreWebView2Environment* env) {
    State& st = *st_;
    if (FAILED(result) || env == nullptr) {
        AppLog::warn("WeProto", "WebView2 环境创建失败 HRESULT=" + hrText(result));
        return S_OK;
    }
    env->AddRef();
    st.env = env;
    auto* handler = new ControllerCompletedHandler(&st);
    const HRESULT hr = env->CreateCoreWebView2Controller(st.hostWnd, handler);
    handler->Release();
    if (FAILED(hr)) AppLog::warn("WeProto", "CreateCoreWebView2Controller 调用失败 HRESULT=" + hrText(hr));
    return S_OK;
}

HRESULT DevToolsEventHandler::Invoke(ICoreWebView2* sender,
                                       ICoreWebView2DevToolsProtocolEventReceivedEventArgs* args) {
    (void)sender;
    State& st = *st_;
    if (args == nullptr) return S_OK;
    LPWSTR raw = nullptr;
    args->get_ParameterObjectAsJson(&raw);
    const std::string jsonText = raw != nullptr ? wideToUtf8Local(raw) : std::string();
    if (raw != nullptr) CoTaskMemFree(raw);
    nlohmann::json parsed = nlohmann::json::parse(jsonText, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) return S_OK;
    const std::string data = parsed.value("data", std::string());
    const long long sessionId = parsed.value("sessionId", 0LL);
    if (data.empty()) return S_OK;
    if (st.webview != nullptr) {
        const std::wstring ack = L"{\"sessionId\":" + std::to_wstring(sessionId) + L"}";
        auto* cb = new CallCompletedHandler(&st);
        st.webview->CallDevToolsProtocolMethod(L"Page.screencastFrameAck", ack.c_str(), cb);
        cb->Release();
    }
    const auto t0 = std::chrono::steady_clock::now();
    const std::string jpeg = base64Decode(data);
    int w = 0;
    int h = 0;
    int n = 0;
    unsigned char* pixels = stbi_load_from_memory((const unsigned char*)jpeg.data(), (int)jpeg.size(),
                                                 &w, &h, &n, 4);
    const double decodeMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (pixels == nullptr) return S_OK;
    const uint64_t now = GetTickCount64();
    {
        std::lock_guard<std::mutex> lock(st.frameMutex);
        st.latestRgba.assign(pixels, pixels + (size_t)w * (size_t)h * 4);
        st.frameW = w;
        st.frameH = h;
        st.frameSeq += 1;
        st.lastJpegBytes = jpeg.size();
        st.frameCount += 1;
        st.totalDecodeMs += (uint64_t)decodeMs;
        st.frameTicks.push_back(now);
        if (st.frameTicks.size() > 40) st.frameTicks.erase(st.frameTicks.begin());
        if (st.firstFrameTick == 0) {
            st.firstFrameTick = now;
            AppLog::info("WeProto", "首帧到达 " + std::to_string(w) + "x" + std::to_string(h) +
                                          "，距启动 " + std::to_string(now - st.startTick) +
                                          " ms，JPEG 解码 " + std::to_string((int)decodeMs) + " ms");
        }
        if (now - st.lastLogTick >= 5000) {
            st.lastLogTick = now;
            double fps = 0.0;
            if (st.frameTicks.size() >= 2) {
                const uint64_t span = st.frameTicks.back() - st.frameTicks.front();
                if (span > 0) fps = (double)(st.frameTicks.size() - 1) * 1000.0 / (double)span;
            }
            AppLog::info("WeProto", "抓帧统计：帧数=" + std::to_string(st.frameCount) +
                                          " 近期fps=" + std::to_string((int)(fps * 10) / 10.0) +
                                          " 平均解码ms=" +
                                          std::to_string((int)(st.totalDecodeMs / std::max<uint64_t>(1, st.frameCount))) +
                                          " JPEG字节=" + std::to_string(st.lastJpegBytes) +
                                          " 分辨率=" + std::to_string(w) + "x" + std::to_string(h));
        }
    }
    stbi_image_free(pixels);
    return S_OK;
}

LRESULT CALLBACK hostWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_ERASEBKGND) return 1;
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

void stopPrototype(State& st) {
    if (st.controller != nullptr) {
        st.controller->Close();
        st.controller->Release();
        st.controller = nullptr;
    }
    if (st.webview != nullptr) {
        st.webview->Release();
        st.webview = nullptr;
    }
    if (st.env != nullptr) {
        st.env->Release();
        st.env = nullptr;
    }
    if (st.hostWnd != nullptr) {
        DestroyWindow(st.hostWnd);
        st.hostWnd = nullptr;
    }
    UnregisterClassW(L"BiliMusicWeProtoHost", GetModuleHandleW(nullptr));
    stopHttpServer(st.server);
    if (st.texture != 0) {
        GLuint texture = st.texture;
        glDeleteTextures(1, &texture);
        st.texture = 0;
        st.texW = 0;
        st.texH = 0;
    }
    {
        std::lock_guard<std::mutex> lock(st.frameMutex);
        st.latestRgba.clear();
        st.uploadScratch.clear();
        st.frameSeq = 0;
        st.uploadedSeq = 0;
        st.frameW = 0;
        st.frameH = 0;
        st.firstFrameTick = 0;
        st.frameCount = 0;
        st.totalDecodeMs = 0;
        st.frameTicks.clear();
    }
    if (st.loader != nullptr) {
        FreeLibrary(st.loader);
        st.loader = nullptr;
    }
    st.controllerReady = false;
    st.screencastStarted = false;
    st.projectDir.clear();
    st.startTick = 0;
    st.navTick = 0;
    st.lastLogTick = 0;
    if (st.comInitialized) {
        CoUninitialize();
        st.comInitialized = false;
    }
    st.active = false;
}

}  // namespace

bool WebSceneProtoStart(const std::string& projectDir) {
    State& st = state();
    if (st.active) return true;
    if (projectDir.empty()) return false;
    const fs::path projectPath(utf8ToWideLocal(projectDir));
    std::error_code ec;
    if (!fs::is_directory(projectPath, ec)) {
        AppLog::warn("WeProto", "Scene 原型工程目录不存在：" + projectDir);
        return false;
    }
    st.active = true;
    st.projectDir = projectDir;
    st.startTick = GetTickCount64();
    st.visible = true;
    const std::string appAssetDir = wideToUtf8Local(exeDirectoryW() + L"\\assets\\webwallgl");
    if (!startHttpServer(st.server, appAssetDir, projectDir)) {
        AppLog::warn("WeProto", "本地 loopback 静态服务启动失败");
        stopPrototype(st);
        return false;
    }
    AppLog::info("WeProto", "loopback 服务已启动：http://127.0.0.1:" + std::to_string(st.server.port) +
                                     " （页面资源 " + appAssetDir + "，壁纸 " + projectDir + "）");
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    st.comInitialized = SUCCEEDED(coHr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = &hostWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"BiliMusicWeProtoHost";
    RegisterClassW(&wc);
    HWND mainWnd = FindWindowW(nullptr, L"bilimusic");
    st.mainWnd = mainWnd;
    int hostW = 1024;
    int hostH = 576;
    int hostX = 80;
    int hostY = 80;
    if (mainWnd != nullptr) {
        RECT rc{};
        GetWindowRect(mainWnd, &rc);
        const int mw = rc.right - rc.left;
        const int mh = rc.bottom - rc.top;
        hostW = std::min(1024, std::max(640, mw - 80));
        hostH = std::min(576, std::max(360, mh - 80));
        hostX = rc.left + (mw - hostW) / 2;
        hostY = rc.top + (mh - hostH) / 2;
    }
    const DWORD exStyle = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    st.hostWnd = CreateWindowExW(exStyle, L"BiliMusicWeProtoHost", L"BiliMusic WE Proto",
                                 WS_POPUP | WS_VISIBLE, hostX, hostY, hostW, hostH, nullptr,
                                 nullptr, GetModuleHandleW(nullptr), nullptr);
    if (st.hostWnd == nullptr) {
        AppLog::warn("WeProto", "创建 WebView2 宿主窗口失败");
        stopPrototype(st);
        return false;
    }
    if (mainWnd != nullptr) {
        // 宿主窗口放在 BiliMusic 主窗口正下方（被主窗口完全遮住，不抢焦点）；
        // 通过 AdditionalBrowserArguments 关闭 Chromium 的遮挡暂停，让它继续渲染供 CDP 抓帧。
        SetWindowPos(st.hostWnd, mainWnd, hostX, hostY, hostW, hostH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    } else {
        ShowWindow(st.hostWnd, SW_SHOWNOACTIVATE);
    }
    const std::wstring loaderPath = exeDirectoryW() + L"\\WebView2Loader.dll";
    st.loader = LoadLibraryW(loaderPath.c_str());
    if (st.loader == nullptr) {
        AppLog::warn("WeProto", "找不到 WebView2Loader.dll（需要与 exe 同目录）：" + wideToUtf8Local(loaderPath));
        stopPrototype(st);
        return false;
    }
    st.createEnv = reinterpret_cast<decltype(st.createEnv)>(
        GetProcAddress(st.loader, "CreateCoreWebView2EnvironmentWithOptions"));
    if (st.createEnv == nullptr) {
        AppLog::warn("WeProto", "WebView2Loader.dll 缺少 CreateCoreWebView2EnvironmentWithOptions");
        stopPrototype(st);
        return false;
    }
    wchar_t tempPath[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tempPath);
    std::wstring userData = std::wstring(tempPath) + L"bilimusic_webview2_proto";
    fs::create_directories(fs::path(userData), ec);
    st.url = L"http://127.0.0.1:" + std::to_wstring(st.server.port) +
             L"/app/index.html?wallpaper=/wallpaper/";
    auto* options = new EnvOptions();
    auto* envHandler = new EnvCompletedHandler(&st);
    const HRESULT hr = st.createEnv(nullptr, userData.c_str(), options, envHandler);
    envHandler->Release();
    options->Release();
    if (FAILED(hr)) {
        AppLog::warn("WeProto", "CreateCoreWebView2EnvironmentWithOptions 失败 HRESULT=" + hrText(hr));
        stopPrototype(st);
        return false;
    }
    AppLog::info("WeProto", "WebView2 原型启动中：" + projectDir);
    return true;
}

bool WebSceneProtoActive() { return state().active; }

void WebSceneProtoTick() {
    State& st = state();
    if (!st.active || !st.controllerReady || st.screencastStarted || st.webview == nullptr) return;
    if (GetTickCount64() - st.navTick < 1500) return;
    st.screencastStarted = true;
    ICoreWebView2DevToolsProtocolEventReceiver* receiver = nullptr;
    if (SUCCEEDED(st.webview->GetDevToolsProtocolEventReceiver(L"Page.screencastFrame", &receiver)) &&
        receiver != nullptr) {
        EventRegistrationToken token{};
        auto* handler = new DevToolsEventHandler(&st);
        receiver->add_DevToolsProtocolEventReceived(handler, &token);
        handler->Release();
        receiver->Release();
    } else {
        AppLog::warn("WeProto", "无法注册 Page.screencastFrame 接收器");
    }
    auto* callback = new CallCompletedHandler(&st);
    st.webview->CallDevToolsProtocolMethod(L"Page.enable", L"{}", callback);
    st.webview->CallDevToolsProtocolMethod(
        L"Page.startScreencast",
        L"{\"format\":\"jpeg\",\"quality\":65,\"maxWidth\":1024,\"maxHeight\":576,\"everyNthFrame\":1}",
        callback);
    callback->Release();
    AppLog::info("WeProto", "已请求 CDP Page.startScreencast（jpeg q65, 1024x576）");
}

ImTextureID WebSceneProtoTexture(int* outWidth, int* outHeight) {
    if (outWidth != nullptr) *outWidth = 0;
    if (outHeight != nullptr) *outHeight = 0;
    State& st = state();
    if (!st.active) return 0;
    WebSceneProtoTick();
    int w = 0;
    int h = 0;
    bool hasNewFrame = false;
    {
        std::lock_guard<std::mutex> lock(st.frameMutex);
        if (st.frameSeq != 0 && st.frameSeq != st.uploadedSeq && !st.latestRgba.empty()) {
            w = st.frameW;
            h = st.frameH;
            st.uploadScratch.assign(st.latestRgba.begin(), st.latestRgba.end());
            st.uploadedSeq = st.frameSeq;
            hasNewFrame = true;
        }
    }
    if (hasNewFrame && w > 0 && h > 0) {
        if (st.texture == 0) {
            GLuint texture = 0;
            glGenTextures(1, &texture);
            glBindTexture(GL_TEXTURE_2D, texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            st.texture = texture;
            st.texW = 0;
            st.texH = 0;
        }
        glBindTexture(GL_TEXTURE_2D, st.texture);
        if (w != st.texW || h != st.texH) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                         st.uploadScratch.data());
            st.texW = w;
            st.texH = h;
        } else {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE,
                            st.uploadScratch.data());
        }
    }
    if (st.texture == 0) return 0;
    if (outWidth != nullptr) *outWidth = st.texW;
    if (outHeight != nullptr) *outHeight = st.texH;
    return (ImTextureID)(intptr_t)st.texture;
}

bool WebSceneProtoLatestFrame(std::vector<unsigned char>* rgba, int* width, int* height,
                              uint64_t* seq) {
    State& st = state();
    if (!st.active) return false;
    std::lock_guard<std::mutex> lock(st.frameMutex);
    if (st.latestRgba.empty()) return false;
    if (rgba != nullptr) *rgba = st.latestRgba;
    if (width != nullptr) *width = st.frameW;
    if (height != nullptr) *height = st.frameH;
    if (seq != nullptr) *seq = st.frameSeq;
    return true;
}

std::string WebSceneProtoStats() {
    State& st = state();
    std::lock_guard<std::mutex> lock(st.frameMutex);
    double fps = 0.0;
    if (st.frameTicks.size() >= 2) {
        const uint64_t span = st.frameTicks.back() - st.frameTicks.front();
        if (span > 0) fps = (double)(st.frameTicks.size() - 1) * 1000.0 / (double)span;
    }
    std::string s = "active=" + std::to_string(st.active ? 1 : 0);
    s += " controllerReady=" + std::to_string(st.controllerReady ? 1 : 0);
    s += " frames=" + std::to_string(st.frameCount);
    s += " size=" + std::to_string(st.frameW) + "x" + std::to_string(st.frameH);
    s += " fps=" + std::to_string(fps);
    s += " firstFrameMs=" +
         std::to_string(st.firstFrameTick != 0 ? (long long)(st.firstFrameTick - st.startTick) : -1);
    s += " avgDecodeMs=" +
         std::to_string(st.frameCount > 0 ? (double)st.totalDecodeMs / (double)st.frameCount : 0.0);
    s += " lastJpegBytes=" + std::to_string(st.lastJpegBytes);
    return s;
}

void WebSceneProtoSetVisible(bool visible) {
    State& st = state();
    st.visible = visible;
    if (st.controller != nullptr) st.controller->put_IsVisible(visible ? TRUE : FALSE);
}

void WebSceneProtoShutdown() { stopPrototype(state()); }

}  // namespace Ui
