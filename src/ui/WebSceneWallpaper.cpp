#include "ui/WebSceneWallpaper.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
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

#include "ui/ImageCache.h"
#include "util/AppLog.h"

namespace Ui {
namespace {

namespace fs = std::filesystem;

constexpr uint64_t kInitTimeoutMs = 15000;
constexpr uint64_t kFirstFrameTimeoutMs = 25000;
constexpr uint64_t kRetryCooldownMs = 15000;
constexpr uint64_t kStatsIntervalMs = 10000;

std::wstring utf8ToWide(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0);
    if (size <= 0) return {};
    std::wstring out((size_t)size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), out.data(), size);
    return out;
}

std::string wideToUtf8(const std::wstring& text) {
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
    auto val = [](unsigned char c) -> int {
        if (c >= 'A' && c <= 'Z') return (int)c - 'A';
        if (c >= 'a' && c <= 'z') return (int)c - 'a' + 26;
        if (c >= '0' && c <= '9') return (int)c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::string out;
    out.reserve(input.size() * 3 / 4);
    int acc = 0;
    int bits = 0;
    for (unsigned char c : input) {
        if (c == '=') break;
        const int d = val(c);
        if (d < 0) continue;
        acc = (acc << 6) | d;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back((char)((acc >> bits) & 0xFF));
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

std::string urlEncodePath(const std::string& path) {
    static const char* kHex = "0123456789ABCDEF";
    std::string out;
    out.reserve(path.size() + 16);
    for (unsigned char c : path) {
        if (std::isalnum(c) != 0 || c == '-' || c == '_' || c == '.' || c == '~' || c == '/') {
            out.push_back((char)c);
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0x0F]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
    return out;
}

std::string lowerAscii(std::string text) {
    for (char& c : text) c = (char)std::tolower((unsigned char)c);
    return text;
}

std::string trimAscii(const std::string& text) {
    size_t a = 0;
    size_t b = text.size();
    while (a < b && (text[a] == ' ' || text[a] == '\t' || text[a] == '\r' || text[a] == '\n')) ++a;
    while (b > a && (text[b - 1] == ' ' || text[b - 1] == '\t' || text[b - 1] == '\r' || text[b - 1] == '\n')) --b;
    return text.substr(a, b - a);
}

std::string readTextFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    in.seekg(0, std::ios::end);
    const std::streamoff size = in.tellg();
    if (size <= 0) return {};
    in.seekg(0, std::ios::beg);
    std::string out((size_t)size, '\0');
    in.read(out.data(), size);
    out.resize((size_t)in.gcount());
    return out;
}

std::string mimeForExtension(const std::string& extRaw) {
    const std::string ext = lowerAscii(extRaw);
    if (ext == ".html" || ext == ".htm") return "text/html; charset=utf-8";
    if (ext == ".js" || ext == ".mjs") return "application/javascript; charset=utf-8";
    if (ext == ".json" || ext == ".map") return "application/json; charset=utf-8";
    if (ext == ".css") return "text/css; charset=utf-8";
    if (ext == ".txt") return "text/plain; charset=utf-8";
    if (ext == ".xml") return "application/xml; charset=utf-8";
    if (ext == ".png") return "image/png";
    if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
    if (ext == ".gif") return "image/gif";
    if (ext == ".webp") return "image/webp";
    if (ext == ".ico") return "image/x-icon";
    if (ext == ".svg") return "image/svg+xml";
    if (ext == ".mp4" || ext == ".m4v") return "video/mp4";
    if (ext == ".webm") return "video/webm";
    if (ext == ".mp3") return "audio/mpeg";
    if (ext == ".m4a") return "audio/mp4";
    if (ext == ".ogg" || ext == ".oga") return "audio/ogg";
    if (ext == ".wav") return "audio/wav";
    if (ext == ".ttf") return "font/ttf";
    if (ext == ".otf") return "font/otf";
    if (ext == ".woff") return "font/woff";
    if (ext == ".woff2") return "font/woff2";
    if (ext == ".wasm") return "application/wasm";
    if (ext == ".glb") return "model/gltf-binary";
    if (ext == ".gltf") return "model/gltf+json";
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
    std::string shimJs;
    bool injectShim = false;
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

struct ByteRange {
    bool requested = false;
    bool valid = false;
    long long start = 0;
    long long end = -1;
};

ByteRange parseRangeHeader(const std::string& header, long long total) {
    ByteRange r;
    const std::string v = trimAscii(header);
    if (v.empty()) return r;
    const std::string lv = lowerAscii(v);
    if (lv.rfind("bytes=", 0) != 0) return r;
    r.requested = true;
    std::string spec = v.substr(6);
    const size_t comma = spec.find(',');
    if (comma != std::string::npos) spec.resize(comma);
    spec = trimAscii(spec);
    const size_t dash = spec.find('-');
    if (dash == std::string::npos) return r;
    const std::string s0 = trimAscii(spec.substr(0, dash));
    const std::string s1 = trimAscii(spec.substr(dash + 1));
    long long start = 0;
    long long end = total - 1;
    if (s0.empty()) {
        if (s1.empty()) return r;
        const long long suffix = std::atoll(s1.c_str());
        if (suffix <= 0) return r;
        start = std::max(0LL, total - suffix);
    } else {
        start = std::atoll(s0.c_str());
        if (!s1.empty()) end = std::atoll(s1.c_str());
        if (end >= total) end = total - 1;
    }
    if (total <= 0 || start < 0 || start >= total || start > end) return r;
    r.valid = true;
    r.start = start;
    r.end = end;
    return r;
}

void serveDiskFile(SOCKET sock, const fs::path& file, bool headOnly, const std::string& rangeHeader) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        sendSimple(sock, 404, "Not Found", "text/plain", "not found", headOnly);
        return;
    }
    in.seekg(0, std::ios::end);
    const long long size = (long long)in.tellg();
    in.seekg(0, std::ios::beg);
    const std::string type = mimeForExtension(wideToUtf8(file.extension().wstring()));
    ByteRange range = parseRangeHeader(rangeHeader, size);
    if (range.requested && !range.valid) {
        std::string h = "HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */" +
                        std::to_string(size) + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        sendAll(sock, h.data(), h.size());
        return;
    }
    long long start = 0;
    long long end = size - 1;
    int code = 200;
    const char* status = "OK";
    if (range.requested && range.valid) {
        start = range.start;
        end = range.end;
        code = 206;
        status = "Partial Content";
    }
    const long long length = end >= start ? (end - start + 1) : 0;
    std::string header = "HTTP/1.1 " + std::to_string(code) + " " + status + "\r\n";
    header += "Content-Type: " + type + "\r\n";
    header += "Accept-Ranges: bytes\r\n";
    if (code == 206) {
        header += "Content-Range: bytes " + std::to_string(start) + "-" + std::to_string(end) + "/" +
                  std::to_string(size) + "\r\n";
    }
    header += "Content-Length: " + std::to_string(length) + "\r\n";
    header += "Cache-Control: no-store\r\nConnection: close\r\n\r\n";
    if (!sendAll(sock, header.data(), header.size()) || headOnly || length <= 0) return;
    in.seekg(start);
    char buffer[65536];
    long long remain = length;
    while (remain > 0 && in) {
        const std::streamsize want = (std::streamsize)std::min<long long>(remain, (long long)sizeof(buffer));
        in.read(buffer, want);
        const std::streamsize got = in.gcount();
        if (got <= 0) break;
        if (!sendAll(sock, buffer, (size_t)got)) break;
        remain -= (long long)got;
    }
}

size_t findAsciiCi(const std::string& hay, const std::string& needle, size_t from = 0) {
    if (needle.empty() || hay.size() < needle.size()) return std::string::npos;
    const std::string lh = lowerAscii(hay);
    const std::string ln = lowerAscii(needle);
    return lh.find(ln, from);
}

std::string injectScriptTag(const std::string& html, const std::string& tag) {
    size_t point = std::string::npos;
    size_t p = findAsciiCi(html, "<head", 0);
    if (p != std::string::npos) {
        const size_t gt = html.find('>', p);
        if (gt != std::string::npos) point = gt + 1;
    }
    if (point == std::string::npos) {
        p = findAsciiCi(html, "<html", 0);
        if (p != std::string::npos) {
            const size_t gt = html.find('>', p);
            if (gt != std::string::npos) point = gt + 1;
        }
    }
    if (point == std::string::npos) point = 0;
    std::string out = html;
    out.insert(point, tag);
    return out;
}

void serveHtmlInjected(SOCKET sock, const fs::path& file, const std::string& scriptTag,
                       bool headOnly) {
    std::string html = readTextFile(file);
    if (html.empty()) {
        sendSimple(sock, 200, "OK", "text/html; charset=utf-8", std::string(), headOnly);
        return;
    }
    const std::string out = injectScriptTag(html, scriptTag);
    sendSimple(sock, 200, "OK", "text/html; charset=utf-8", out, headOnly);
}

bool safeRelativePath(const std::string& rel, fs::path* out) {
    if (rel.empty()) { *out = fs::path(L"index.html"); return true; }
    fs::path p(utf8ToWide(rel));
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
    std::string rangeHeader;
    const std::string lowerReq = lowerAscii(request);
    const size_t rp = lowerReq.find("\r\nrange:");
    if (rp != std::string::npos) {
        const size_t vs = rp + 8;
        const size_t ve = lowerReq.find("\r\n", vs);
        rangeHeader = request.substr(vs, ve == std::string::npos ? std::string::npos : ve - vs);
    }
    if (target == "/__bilimusic/shim.js") {
        sendSimple(client, 200, "OK", "application/javascript; charset=utf-8", server.shimJs, headOnly);
        return;
    }
    if (target == "/" || target == "/app" || target == "/app/") target = "/app/index.html";
    fs::path base;
    std::string rel;
    bool underWallpaper = false;
    if (target.rfind("/app/", 0) == 0) {
        base = fs::path(utf8ToWide(server.appDir));
        rel = target.substr(5);
    } else if (target.rfind("/wallpaper/", 0) == 0) {
        base = fs::path(utf8ToWide(server.wallpaperDir));
        rel = target.substr(11);
        underWallpaper = true;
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
    const std::string ext = lowerAscii(wideToUtf8(file.extension().wstring()));
    if (underWallpaper && server.injectShim && (ext == ".html" || ext == ".htm")) {
        serveHtmlInjected(client, file, "<script src=\"/__bilimusic/shim.js\"></script>\n", headOnly);
    } else {
        serveDiskFile(client, file, headOnly, rangeHeader);
    }
}

void stopHttpServer(HttpServer& server);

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
                     const std::string& wallpaperDir, bool injectShim, const std::string& shimJs) {
    server.stop.store(false);
    server.listenSock = INVALID_SOCKET;
    server.port = 0;
    server.wsaStarted = false;
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
    server.wsaStarted = true;
    server.appDir = appDir;
    server.wallpaperDir = wallpaperDir;
    server.injectShim = injectShim;
    server.shimJs = shimJs;
    server.listenSock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (server.listenSock == INVALID_SOCKET) {
        stopHttpServer(server);
        return false;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(server.listenSock, (sockaddr*)&addr, (int)sizeof(addr)) != 0 ||
        ::listen(server.listenSock, 32) != 0) {
        stopHttpServer(server);
        return false;
    }
    int addrLen = (int)sizeof(addr);
    if (getsockname(server.listenSock, (sockaddr*)&addr, &addrLen) != 0) {
        stopHttpServer(server);
        return false;
    }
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

// ------------------------- WebView2 + CDP -------------------------

enum class Kind { None, Scene, Web };

std::string kindName(Kind kind) {
    if (kind == Kind::Scene) return "scene";
    if (kind == Kind::Web) return "web";
    return "";
}

struct State {
    bool active = false;
    Kind kind = Kind::None;
    std::string key;
    std::string projectDir;
    std::string entryFile;
    std::string lastError;
    std::string failedKey;
    uint64_t failedTick = 0;
    int generation = 0;
    bool comInitialized = false;
    HMODULE loader = nullptr;
    HRESULT (STDMETHODCALLTYPE* createEnv)(PCWSTR, PCWSTR, ICoreWebView2EnvironmentOptions*,
        ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*) = nullptr;
    HttpServer server;
    HWND hostWnd = nullptr;
    ICoreWebView2Environment* env = nullptr;
    ICoreWebView2Controller* controller = nullptr;
    ICoreWebView2* webview = nullptr;
    bool controllerReady = false;
    bool receiverRegistered = false;
    std::mutex jpegMutex;
    std::condition_variable jpegCv;
    std::string pendingJpegB64;
    bool pendingJpegReady = false;
    bool jpegWorkerStop = false;
    std::thread jpegWorker;
    bool screencastStarted = false;
    uint64_t startTick = 0;
    uint64_t navTick = 0;
    std::atomic<uint64_t> firstFrameTick{0};
    uint64_t lastLogTick = 0;
    uint64_t screencastStartTick = 0;
    uint64_t screencastDelayUntil = 0;
    std::wstring url;
    int hostW = 0;
    int hostH = 0;
    std::atomic<int> targetW{1280};
    std::atomic<int> targetH{800};
    std::atomic<bool> suspended{false};
    std::string callbackError;
    std::mutex frameMutex;
    unsigned char* latestRgb = nullptr;  // stb 解码后的 RGB 帧，主线程上传后释放；避免整帧 vector 拷贝
    int captureTier = 0;      // 0=窗口态（按启动时窗口像素）；1=全屏/大窗口（按主显示器原生分辨率）
    int pendingTier = -1;
    uint64_t pendingSince = 0;
    bool restartRequested = false;
    bool foreground = true;
    int appliedFps = 0;
    std::string performance = "balanced";  // saver / balanced / high
    int fpsForeground = 30;
    int fpsBackground = 15;
    bool profileRestart = false;
    GLuint prevTexture = 0;
    int prevTexW = 0;
    int prevTexH = 0;
    uint64_t fadeStartTick = 0;
    bool replaceTextureOnNextFrame = false;
    uint64_t lastCacheSaveTick = 0;
    int frameW = 0;
    int frameH = 0;
    uint64_t frameSeq = 0;
    uint64_t frameCount = 0;
    uint64_t totalDecodeMs = 0;
    uint64_t lastJpegBytes = 0;
    std::vector<uint64_t> frameTicks;
    GLuint texture = 0;
    int texW = 0;
    int texH = 0;
    uint64_t uploadedSeq = 0;
    uint64_t pendingAckSession = 0;
    bool pendingAck = false;
    uint64_t pendingAckDue = 0;
    uint64_t lastAckTick = 0;
};

State& state() {
    static State s;
    return s;
}

// 抓帧解码线程：base64 解码 + JPEG→RGB + 统计全部离开 UI/WebView2 事件线程；
// 若解码跟不上，只保留最新一帧压缩数据（丢中间帧），避免队列无界增长或拖住消息泵。
void decodeWorker(State* st) {
    for (;;) {
        std::string b64;
        {
            std::unique_lock<std::mutex> lock(st->jpegMutex);
            st->jpegCv.wait(lock, [&] { return st->jpegWorkerStop || st->pendingJpegReady; });
            if (st->jpegWorkerStop) return;
            b64 = std::move(st->pendingJpegB64);
            st->pendingJpegB64.clear();
            st->pendingJpegReady = false;
        }
        if (b64.empty()) continue;
        const uint64_t now = GetTickCount64();
        const auto t0 = std::chrono::steady_clock::now();
        const std::string jpeg = base64Decode(b64);
        int w = 0;
        int h = 0;
        int n = 0;
        unsigned char* pixels = stbi_load_from_memory((const unsigned char*)jpeg.data(),
                                                      (int)jpeg.size(), &w, &h, &n, 3);
        const double decodeMs =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (pixels == nullptr) continue;
        unsigned char* replaced = nullptr;
        {
            std::lock_guard<std::mutex> lock(st->frameMutex);
            replaced = st->latestRgb;
            st->latestRgb = pixels;
            st->frameW = w;
            st->frameH = h;
            st->frameSeq += 1;
            st->lastJpegBytes = jpeg.size();
            st->frameCount += 1;
            st->totalDecodeMs += (uint64_t)decodeMs;
            st->frameTicks.push_back(now);
            if (st->frameTicks.size() > 40) st->frameTicks.erase(st->frameTicks.begin());
            if (st->firstFrameTick.load() == 0) {
                st->firstFrameTick.store(now);
                AppLog::info("WeWeb", "首帧到达 " + std::to_string(w) + "x" + std::to_string(h) +
                                          "，距启动 " + std::to_string(now - st->startTick) +
                                          " ms，JPEG 解码 " + std::to_string((int)decodeMs) + " ms");
                st->lastLogTick = now;
            }
            if (now - st->lastLogTick >= kStatsIntervalMs) {
                st->lastLogTick = now;
                double fps = 0.0;
                if (st->frameTicks.size() >= 2) {
                    const uint64_t span = st->frameTicks.back() - st->frameTicks.front();
                    if (span > 0) fps = (double)(st->frameTicks.size() - 1) * 1000.0 / (double)span;
                }
                AppLog::info("WeWeb", "抓帧统计：帧数=" + std::to_string(st->frameCount) +
                                          " 近期fps=" + std::to_string((int)(fps * 10) / 10.0) +
                                          " 平均解码ms=" +
                                          std::to_string((int)(st->totalDecodeMs / std::max<uint64_t>(1, st->frameCount))) +
                                          " JPEG字节=" + std::to_string(st->lastJpegBytes) +
                                          " 分辨率=" + std::to_string(w) + "x" + std::to_string(h));
            }
        }
        if (replaced != nullptr) stbi_image_free(replaced);
    }
}

// 宿主/抓帧分辨率分两档：
//  - 窗口态：按启动时窗口的实际像素（1:1，窗口内不再固定 2560×1440，CPU/带宽大幅下降）；
//  - 全屏/大窗口（宽≥1900 或高≥1000）：按主显示器原生分辨率（如 2560×1440，4K 屏到 3840×2160）。
// 档位变化不修改运行中 WebView2 的宿主动窗口（高分辨率下运行中 put_Bounds 会把 UI 消息泵灌满），
// 而是在防抖后整实例重开；宿主始终位于屏幕外 (-32000,-32000)，不会遮挡主窗口。
void primaryDisplaySize(int* outW, int* outH) {
    int w = 0;
    int h = 0;
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmPelsWidth > 0 &&
        dm.dmPelsHeight > 0) {
        w = (int)dm.dmPelsWidth;
        h = (int)dm.dmPelsHeight;
    } else {
        w = GetSystemMetrics(SM_CXSCREEN);
        h = GetSystemMetrics(SM_CYSCREEN);
    }
    if (w <= 0 || h <= 0) { w = 2560; h = 1440; }
    if (w > 3840) { h = (int)std::lround((double)h * 3840.0 / (double)w); w = 3840; }
    if (h > 2160) { w = (int)std::lround((double)w * 2160.0 / (double)h); h = 2160; }
    w &= ~1;
    h &= ~1;
    if (w < 2) w = 2560;
    if (h < 2) h = 1440;
    *outW = w;
    *outH = h;
}

int tierForTarget(int targetW, int targetH) {
    return (targetW >= 1900 || targetH >= 1000) ? 1 : 0;
}

void captureSizeForTarget(int targetW, int targetH, int tier, const std::string& profile,
                          int* outW, int* outH) {
    if (tier >= 1) {
        primaryDisplaySize(outW, outH);
    } else {
        *outW = std::max(320, targetW);
        *outH = std::max(180, targetH);
    }
    int w = *outW;
    int h = *outH;
    // 省电档：像素量降到约 49%（线性 0.7 倍），配合 24fps 与 low 后处理明显降负载。
    if (profile == "saver") {
        w = std::max(640, (int)std::lround((double)w * 0.7));
        h = std::max(360, (int)std::lround((double)h * 0.7));
    }
    if (w > 3840) { h = (int)std::lround((double)h * 3840.0 / (double)w); w = 3840; }
    if (h > 2160) { w = (int)std::lround((double)w * 2160.0 / (double)h); h = 2160; }
    w &= ~1;
    h &= ~1;
    if (w < 2) w = 2;
    if (h < 2) h = 2;
    *outW = w;
    *outH = h;
}

std::string hrText(HRESULT hr) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "0x%08lX", (unsigned long)hr);
    return std::string(buf);
}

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
    virtual ~ComBase() = default;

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
    virtual ~EnvOptions() = default;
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
class EnvCompletedHandler;
class DevToolsEventHandler;

class ControllerCompletedHandler
    : public ComBase<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler,
                     ControllerCompletedHandler> {
public:
    ControllerCompletedHandler(State* st, int gen)
        : ComBase(iidOf(L"6c4819f3-c9b7-4260-8127-c9f5bde7f68c")), st_(st), gen_(gen) {}
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, ICoreWebView2Controller* controller) override;

private:
    State* st_;
    int gen_;
};

class EnvCompletedHandler
    : public ComBase<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler,
                     EnvCompletedHandler> {
public:
    EnvCompletedHandler(State* st, int gen)
        : ComBase(iidOf(L"4e8a3389-c9d8-4bd2-b6b5-124fee6cc14d")), st_(st), gen_(gen) {}
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, ICoreWebView2Environment* env) override;

private:
    State* st_;
    int gen_;
};

class DevToolsEventHandler
    : public ComBase<ICoreWebView2DevToolsProtocolEventReceivedEventHandler,
                     DevToolsEventHandler> {
public:
    DevToolsEventHandler(State* st, int gen)
        : ComBase(iidOf(L"e2fda4be-5456-406c-a261-3d452138362c")), st_(st), gen_(gen) {}
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* sender,
                                     ICoreWebView2DevToolsProtocolEventReceivedEventArgs* args) override;

private:
    State* st_;
    int gen_;
};

HRESULT ControllerCompletedHandler::Invoke(HRESULT result, ICoreWebView2Controller* controller) {
    State& st = *st_;
    if (!st.active || st.generation != gen_) {
        if (controller != nullptr) controller->Close();
        return S_OK;
    }
    if (FAILED(result) || controller == nullptr) {
        st.callbackError = "WebView2 控制器创建失败 HRESULT=" + hrText(result);
        return S_OK;
    }
    controller->AddRef();
    st.controller = controller;
    if (FAILED(controller->get_CoreWebView2(&st.webview)) || st.webview == nullptr) {
        st.callbackError = "无法取得 WebView2 核心对象 ICoreWebView2";
        return S_OK;
    }
    RECT rc{};
    GetClientRect(st.hostWnd, &rc);
    controller->put_Bounds(rc);
    controller->put_IsVisible(TRUE);
    ICoreWebView2Settings* settings = nullptr;
    if (SUCCEEDED(st.webview->get_Settings(&settings)) && settings != nullptr) {
        settings->put_AreDefaultContextMenusEnabled(FALSE);
        settings->put_IsStatusBarEnabled(FALSE);
        settings->put_AreDefaultScriptDialogsEnabled(FALSE);
        settings->Release();
    }
    st.controllerReady = true;
    st.navTick = GetTickCount64();
    st.screencastDelayUntil = st.navTick + 1200;
    auto* cb = new CallCompletedHandler(&st);
    st.webview->CallDevToolsProtocolMethod(L"Page.enable", L"{}", cb);
    cb->Release();
    AppLog::info("WeWeb", std::string("WebView2 控制器就绪（") +
                               (st.kind == Kind::Scene ? "场景" : "网页") + "），导航到 " +
                               wideToUtf8(st.url));
    st.webview->Navigate(st.url.c_str());
    return S_OK;
}

HRESULT EnvCompletedHandler::Invoke(HRESULT result, ICoreWebView2Environment* env) {
    State& st = *st_;
    if (!st.active || st.generation != gen_) return S_OK;
    if (FAILED(result) || env == nullptr) {
        st.callbackError = "WebView2 环境创建失败 HRESULT=" + hrText(result) +
                           "（请确认系统已安装 WebView2 Runtime）";
        return S_OK;
    }
    env->AddRef();
    st.env = env;
    auto* handler = new ControllerCompletedHandler(&st, gen_);
    const HRESULT hr = env->CreateCoreWebView2Controller(st.hostWnd, handler);
    handler->Release();
    if (FAILED(hr)) {
        st.callbackError = "CreateCoreWebView2Controller 调用失败 HRESULT=" + hrText(hr);
    }
    return S_OK;
}

HRESULT DevToolsEventHandler::Invoke(ICoreWebView2* sender,
                                     ICoreWebView2DevToolsProtocolEventReceivedEventArgs* args) {
    (void)sender;
    State& st = *st_;
    if (!st.active || st.generation != gen_ || args == nullptr) return S_OK;
    LPWSTR raw = nullptr;
    args->get_ParameterObjectAsJson(&raw);
    const std::string jsonText = raw != nullptr ? wideToUtf8(raw) : std::string();
    if (raw != nullptr) CoTaskMemFree(raw);
    nlohmann::json parsed = nlohmann::json::parse(jsonText, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) return S_OK;
    const std::string data = parsed.value("data", std::string());
    const long long sessionId = parsed.value("sessionId", 0LL);
    if (data.empty()) return S_OK;
    // 立即回执（页面侧已限 30fps）；解码交给 decodeWorker，回调只入队最新压缩帧。
    if (st.webview != nullptr && sessionId != 0) {
        const std::wstring ack = L"{\"sessionId\":" + std::to_wstring(sessionId) + L"}";
        auto* ackCb = new CallCompletedHandler(&st);
        st.webview->CallDevToolsProtocolMethod(L"Page.screencastFrameAck", ack.c_str(), ackCb);
        ackCb->Release();
    }
    {
        std::lock_guard<std::mutex> lock(st.jpegMutex);
        st.pendingJpegB64.assign(data);
        st.pendingJpegReady = true;
    }
    st.jpegCv.notify_one();
    return S_OK;
}

LRESULT CALLBACK hostWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_ERASEBKGND) return 1;
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

void ensureHostClass() {
    static bool registered = false;
    if (registered) return;
    registered = true;
    WNDCLASSW wc{};
    wc.lpfnWndProc = &hostWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"BiliMusicWeWebHost";
    RegisterClassW(&wc);
}

std::string buildWebShim(const fs::path& projectPath) {
    nlohmann::json props = nlohmann::json::object();
    std::string text = readTextFile(projectPath / L"project.json");
    if (!text.empty()) {
        nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
        if (!j.is_discarded() && j.is_object()) {
            auto addProps = [&](const nlohmann::json& container) {
                if (!container.is_object()) return;
                for (auto it = container.begin(); it != container.end(); ++it) {
                    if (!it.value().is_object()) continue;
                    nlohmann::json entry = nlohmann::json::object();
                    if (it.value().contains("value")) {
                        entry["value"] = it.value()["value"];
                    } else {
                        const std::string type = it.value().value("type", std::string());
                        if (type == "bool" || type == "checkbox") entry["value"] = false;
                        else if (type == "color") entry["value"] = "1 1 1";
                        else if (type == "slider") entry["value"] = 0;
                        else if (type == "combo") entry["value"] = 0;
                        else entry["value"] = "";
                    }
                    props[it.key()] = entry;
                }
            };
            if (j.contains("general") && j["general"].is_object() && j["general"].contains("properties")) {
                addProps(j["general"]["properties"]);
            }
            if (j.contains("userProperties") && j["userProperties"].is_object()) {
                addProps(j["userProperties"]);
            }
        }
    }
    const std::string propsJson = props.dump();
    std::string js = R"JS((function () {
  if (window.__biliWeShimInstalled) return;
  window.__biliWeShimInstalled = true;
  var __biliFps = 30;
  if (!window.__biliRafLimited && window.requestAnimationFrame) {
    window.__biliRafLimited = true;
    var nativeRaf = window.requestAnimationFrame.bind(window);
    var minStep = 1000 / __biliFps, lastTs = 0, nextId = 1, queue = [], scheduled = false;
    function tick(ts) {
      scheduled = false;
      if (ts - lastTs < minStep - 0.5) { scheduled = true; nativeRaf(tick); return; }
      lastTs = ts;
      var items = queue; queue = [];
      for (var i = 0; i < items.length; i++) {
        if (items[i] && !items[i].dead) {
          try { items[i].cb(ts); } catch (err) { (function (e) { setTimeout(function () { throw e; }, 0); })(err); }
        }
      }
      if (queue.length) { scheduled = true; nativeRaf(tick); }
    }
    window.requestAnimationFrame = function (cb) {
      var id = nextId++;
      queue.push({ id: id, cb: cb, dead: false });
      if (!scheduled && queue.length) { scheduled = true; nativeRaf(tick); }
      return id;
    };
    window.cancelAnimationFrame = function (id) {
      for (var i = 0; i < queue.length; i++) { if (queue[i].id === id) { queue[i].dead = true; break; } }
    };
    window.__biliSetRafFps = function (fps) {
      var n = Number(fps);
      if (n > 0) { minStep = 1000 / Math.max(1, Math.min(60, n)); }
    };
  }
  var __weProps = )JS";
    js += propsJson;
    js += R"JS(;
  var __listener = null;
  function __sendGeneralProps() {
    if (!__listener) return;
    try { if (typeof __listener.applyGeneralProperties === 'function') __listener.applyGeneralProperties({ fps: __biliFps }); } catch (e) {}
  }
  function __sendProps() {
    if (!__listener) return;
    __sendGeneralProps();
    try { if (typeof __listener.applyUserProperties === 'function') __listener.applyUserProperties(__weProps); } catch (e) {}
  }
  try {
    Object.defineProperty(window, 'wallpaperPropertyListener', {
      configurable: true,
      get: function () { return __listener; },
      set: function (v) { __listener = v; setTimeout(__sendProps, 0); }
    });
  } catch (e) { try { window.wallpaperPropertyListener = null; } catch (e2) {} }
  window.addEventListener('load', function () { setTimeout(__sendProps, 60); });
  var __audioCbs = [];
  var __audioData = new Array(128);
  for (var ai = 0; ai < 128; ai++) __audioData[ai] = 0;
  window.wallpaperRegisterAudioListener = function (cb) {
    if (typeof cb !== 'function') return;
    __audioCbs.push(cb);
    try { cb(__audioData); } catch (e) {}
  };
  window.__bilimusicFeedAudio = function (arr) {
    if (!arr) return;
    for (var ai = 0; ai < 128 && ai < arr.length; ai++) __audioData[ai] = arr[ai];
    for (var j = 0; j < __audioCbs.length; j++) { try { __audioCbs[j](__audioData); } catch (e) {} }
  };
  setInterval(function () {
    for (var j = 0; j < __audioCbs.length; j++) { try { __audioCbs[j](__audioData); } catch (e) {} }
  }, 33);
  window.wallpaperRegisterMediaPlaybackListener = function (cb) {
    if (typeof cb === 'function') { try { cb({ state: 'playing' }); } catch (e) {} }
  };
  window.wallpaperRegisterMediaStatusListener = function () {};
  window.wallpaperRegisterMediaThumbnailListener = function () {};
  window.wallpaperRequestCustomise = function () {};
  window.__biliWallpaperSetFps = function (fps) {
    var n = Number(fps);
    if (!(n > 0)) return;
    __biliFps = Math.max(1, Math.min(60, n));
    if (typeof window.__biliSetRafFps === 'function') window.__biliSetRafFps(__biliFps);
    __sendGeneralProps();
  };
})();
)JS";
    return js;
}

void stopWeb(State& st, const std::string& reason) {
    st.generation += 1;
    st.active = false;
    st.pendingAck = false;
    st.lastAckTick = 0;
    {
        std::lock_guard<std::mutex> lock(st.jpegMutex);
        st.jpegWorkerStop = true;
        st.pendingJpegB64.clear();
        st.pendingJpegReady = false;
    }
    st.jpegCv.notify_all();
    if (st.jpegWorker.joinable()) st.jpegWorker.join();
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
    stopHttpServer(st.server);
    // 保留 st.texture 作为过渡占位：切换壁纸/重开 WebView2 时继续显示上一画面，
    // 等新壁纸首帧上传后再替换；prevTexture 只是正在淡出的旧图，停用时可以直接释放。
    if (st.prevTexture != 0) {
        GLuint prev = st.prevTexture;
        glDeleteTextures(1, &prev);
        st.prevTexture = 0;
        st.prevTexW = 0;
        st.prevTexH = 0;
        st.fadeStartTick = 0;
    }
    st.replaceTextureOnNextFrame = (st.texture != 0);
    unsigned char* leftover = nullptr;
    {
        std::lock_guard<std::mutex> lock(st.frameMutex);
        leftover = st.latestRgb;
        st.latestRgb = nullptr;
        st.frameSeq = 0;
        st.uploadedSeq = 0;
        st.frameW = 0;
        st.frameH = 0;
        st.frameCount = 0;
        st.totalDecodeMs = 0;
        st.lastJpegBytes = 0;
        st.frameTicks.clear();
    }
    if (leftover != nullptr) stbi_image_free(leftover);
    if (st.loader != nullptr) {
        FreeLibrary(st.loader);
        st.loader = nullptr;
    }
    st.controllerReady = false;
    st.receiverRegistered = false;
    st.screencastStarted = false;
    st.firstFrameTick = 0;
    st.lastLogTick = 0;
    st.callbackError.clear();
    st.projectDir.clear();
    st.entryFile.clear();
    st.key.clear();
    st.kind = Kind::None;
    st.startTick = 0;
    st.navTick = 0;
    st.hostW = 0;
    st.hostH = 0;
    st.captureTier = 0;
    st.pendingTier = -1;
    st.pendingSince = 0;
    st.restartRequested = false;
    st.appliedFps = 0;
    if (st.comInitialized) {
        CoUninitialize();
        st.comInitialized = false;
    }
    if (!reason.empty()) AppLog::info("WeWeb", reason);
}

void failWeb(State& st, const std::string& msg) {
    const std::string key = st.key;
    AppLog::warn("WeWeb", msg);
    stopWeb(st, "");
    st.lastError = msg;
    st.failedKey = key;
    st.failedTick = GetTickCount64();
}

void syncHostWindow(State& st) {
    if (st.hostWnd == nullptr) return;
    // 宿主窗口始终放在屏幕外的最底层，只用于 WebView2 离屏渲染与 CDP 抓帧。
    // 高分辨率宿主（2560×1440 或更大）可以大于 BiliMusic 主窗口，但永远不会出现在桌面/全屏上，
    // 也不再依赖主窗口遮挡或 Z 序，因此全屏/退出全屏/移动主窗口都不会露出宿主窗口。
    SetWindowPos(st.hostWnd, HWND_BOTTOM, -32000, -32000, st.hostW, st.hostH,
                 SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
}

void tickWeb(State& st) {
    if (!st.active || st.webview == nullptr || st.controller == nullptr) return;
    const uint64_t now = GetTickCount64();
    if (!st.callbackError.empty()) {
        const std::string msg = st.callbackError;
        st.callbackError.clear();
        failWeb(st, msg);
        return;
    }
    if (!st.controllerReady) {
        if (now - st.startTick > kInitTimeoutMs) {
            failWeb(st, "WebView2 初始化超时（请确认系统已安装 WebView2 Runtime）");
        }
        return;
    }
    if (st.suspended.load()) return;
    if (st.profileRestart) {
        st.profileRestart = false;
        st.restartRequested = true;
        return;
    }
    // 只有窗口档 ↔ 全屏档变化才重开 WebView2（防抖 300ms）；窗口内部拖动不重开、不调 put_Bounds。
    const int wantTier = st.performance == "high" ? 1 : tierForTarget(st.targetW.load(), st.targetH.load());
    if (wantTier != st.captureTier) {
        if (wantTier != st.pendingTier) {
            st.pendingTier = wantTier;
            st.pendingSince = now;
        } else if (now - st.pendingSince >= 300) {
            st.restartRequested = true;
            return;
        }
    } else {
        st.pendingTier = -1;
        st.pendingSince = 0;
    }
    syncHostWindow(st);
    if (!st.receiverRegistered) {
        ICoreWebView2DevToolsProtocolEventReceiver* receiver = nullptr;
        if (SUCCEEDED(st.webview->GetDevToolsProtocolEventReceiver(L"Page.screencastFrame", &receiver)) &&
            receiver != nullptr) {
            EventRegistrationToken token{};
            auto* handler = new DevToolsEventHandler(&st, st.generation);
            receiver->add_DevToolsProtocolEventReceived(handler, &token);
            handler->Release();
            receiver->Release();
            st.receiverRegistered = true;
        } else {
            failWeb(st, "无法注册 Page.screencastFrame 接收器");
            return;
        }
    }
    if (!st.screencastStarted && now >= st.screencastDelayUntil) {
        const std::wstring args =
            L"{\"format\":\"jpeg\",\"quality\":82,\"maxWidth\":" + std::to_wstring(st.hostW) +
            L",\"maxHeight\":" + std::to_wstring(st.hostH) + L",\"everyNthFrame\":1}";
        auto* cb = new CallCompletedHandler(&st);
        st.webview->CallDevToolsProtocolMethod(L"Page.startScreencast", args.c_str(), cb);
        cb->Release();
        st.screencastStarted = true;
        st.screencastStartTick = now;
        AppLog::info("WeWeb", "请求 CDP 抓帧（jpeg q82, " + std::to_string(st.hostW) + "x" +
                                  std::to_string(st.hostH) + ", 上限约 30fps）");
    }
    if (st.firstFrameTick == 0 && st.screencastStarted &&
        now - st.screencastStartTick > kFirstFrameTimeoutMs) {
        failWeb(st, "WebView2 壁纸在 25 秒内没有输出画面（页面可能加载失败或使用了不支持的接口）");
    }
    // 前台约 30fps；窗口失去焦点时降到约 15fps（页面侧 rAF 与 WebWallGL 同步调整）。
    if (st.firstFrameTick.load() != 0) {
        const int wantFps = st.foreground ? st.fpsForeground : st.fpsBackground;
        if (st.appliedFps != wantFps) {
            const std::wstring script =
                L"if (window.__biliWallpaperSetFps) window.__biliWallpaperSetFps(" +
                std::to_wstring(wantFps) + L");";
            st.webview->ExecuteScript(script.c_str(), nullptr);
            st.appliedFps = wantFps;
        }
    }
}

bool startWeb(State& st, const std::string& dir, Kind kind, const std::string& entryRaw,
              std::string* errorOut) {
    auto fail = [&](const std::string& msg) -> bool {
        if (errorOut != nullptr) *errorOut = msg;
        AppLog::warn("WeWeb", msg);
        stopWeb(st, "");
        return false;
    };
    std::error_code ec;
    const fs::path projectPath(utf8ToWide(dir));
    if (!fs::is_directory(projectPath, ec)) return fail("壁纸工程目录不存在：" + dir);
    std::string entry = entryRaw;
    if (kind == Kind::Scene) {
        const bool hasScene = fs::is_regular_file(projectPath / L"scene.pkg", ec) ||
                              fs::is_regular_file(projectPath / L"scene.json", ec);
        if (!hasScene) return fail("场景工程缺少 scene.pkg / scene.json");
    } else if (kind == Kind::Web) {
        if (entry.empty()) entry = "index.html";
        if (!fs::is_regular_file(projectPath / utf8ToWide(entry), ec)) {
            return fail("网页入口文件不存在：" + entry);
        }
    } else {
        return fail("不支持的 WebView2 壁纸类型");
    }
    const fs::path exeDir(exeDirectoryW());
    const fs::path appAssetDir = exeDir / L"assets" / L"webwallgl";
    if (kind == Kind::Scene) {
        if (!fs::is_regular_file(appAssetDir / L"index.html", ec) ||
            !fs::is_regular_file(appAssetDir / L"webwallgl.global.min.js", ec)) {
            return fail("缺少 WebWallGL 资源（assets\\webwallgl），请重新安装或运行构建脚本");
        }
    }
    const std::wstring loaderPath = exeDir.wstring() + L"\\WebView2Loader.dll";
    if (!fs::is_regular_file(loaderPath, ec)) {
        return fail("缺少 WebView2Loader.dll（应与 bilimusic.exe 同目录），场景/网页壁纸不可用");
    }

    st.active = true;
    st.kind = kind;
    st.projectDir = dir;
    st.entryFile = kind == Kind::Web ? entry : std::string();
    st.key = kindName(kind) + "|" + dir + "|" + st.entryFile;
    st.generation += 1;
    const int gen = st.generation;
    st.startTick = GetTickCount64();
    st.lastError.clear();
    st.callbackError.clear();
    st.firstFrameTick.store(0);
    st.lastLogTick = 0;
    st.pendingAck = false;
    st.lastAckTick = 0;
    {
        std::lock_guard<std::mutex> lock(st.jpegMutex);
        st.jpegWorkerStop = false;
        st.pendingJpegB64.clear();
        st.pendingJpegReady = false;
    }
    if (st.jpegWorker.joinable()) st.jpegWorker.join();
    st.jpegWorker = std::thread(decodeWorker, &st);

    st.captureTier = st.performance == "high" ? 1 : tierForTarget(st.targetW.load(), st.targetH.load());
    captureSizeForTarget(st.targetW.load(), st.targetH.load(), st.captureTier, st.performance,
                         &st.hostW, &st.hostH);
    st.pendingTier = -1;
    st.pendingSince = 0;
    st.restartRequested = false;
    st.appliedFps = 0;
    st.lastCacheSaveTick = 0;
    if (st.texture != 0) st.replaceTextureOnNextFrame = true;

    std::string shim;
    if (kind == Kind::Web) shim = buildWebShim(projectPath);

    if (!startHttpServer(st.server, wideToUtf8(appAssetDir.wstring()), dir, kind == Kind::Web, shim)) {
        return fail("本地 loopback 静态服务启动失败");
    }
    if (kind == Kind::Scene) {
        st.url = L"http://127.0.0.1:" + std::to_wstring(st.server.port) +
                 L"/app/index.html?wallpaper=/wallpaper/&profile=" + utf8ToWide(st.performance);
    } else {
        st.url = L"http://127.0.0.1:" + std::to_wstring(st.server.port) + L"/wallpaper/" +
                 utf8ToWide(urlEncodePath(entry));
    }

    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    st.comInitialized = SUCCEEDED(coHr);

    ensureHostClass();
    // 离屏渲染：宿主窗口创建在屏幕外 (-32000,-32000)，尺寸 = 抓帧分辨率（可大于主窗口）。
    // 配合 Chromium 的关闭遮挡暂停参数持续出帧；用户永远看不到这个窗口。
    st.hostWnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"BiliMusicWeWebHost",
                                 L"BiliMusic WE Wallpaper", WS_POPUP | WS_VISIBLE, -32000, -32000,
                                 st.hostW, st.hostH, nullptr, nullptr, GetModuleHandleW(nullptr),
                                 nullptr);
    if (st.hostWnd == nullptr) return fail("创建 WebView2 宿主窗口失败");
    SetWindowPos(st.hostWnd, HWND_BOTTOM, -32000, -32000, st.hostW, st.hostH,
                 SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
    ShowWindow(st.hostWnd, SW_SHOWNOACTIVATE);

    st.loader = LoadLibraryW(loaderPath.c_str());
    if (st.loader == nullptr) {
        return fail("无法加载 WebView2Loader.dll（" + wideToUtf8(loaderPath) + "）");
    }
    st.createEnv = reinterpret_cast<decltype(st.createEnv)>(
        GetProcAddress(st.loader, "CreateCoreWebView2EnvironmentWithOptions"));
    if (st.createEnv == nullptr) {
        return fail("WebView2Loader.dll 缺少 CreateCoreWebView2EnvironmentWithOptions");
    }
    std::wstring userData;
    const char* userDataEnv = std::getenv("BILIMUSIC_WEBVIEW2_USERDATA");
    if (userDataEnv != nullptr && *userDataEnv != '\0') {
        userData = utf8ToWide(userDataEnv);
    } else {
        wchar_t tempPath[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, tempPath);
        userData = std::wstring(tempPath) + L"bilimusic_webview2_wallpaper";
    }
    fs::create_directories(fs::path(userData), ec);

    auto* options = new EnvOptions();
    auto* envHandler = new EnvCompletedHandler(&st, gen);
    const HRESULT hr = st.createEnv(nullptr, userData.c_str(), options, envHandler);
    envHandler->Release();
    options->Release();
    if (FAILED(hr)) {
        return fail("CreateCoreWebView2EnvironmentWithOptions 失败 HRESULT=" + hrText(hr) +
                    "（请确认系统已安装 WebView2 Runtime）");
    }
    AppLog::info("WeWeb", std::string("开始加载") + (kind == Kind::Scene ? "场景" : "网页") +
                              "壁纸：" + dir +
                              (kind == Kind::Web ? ("（入口 " + entry + "）") : "") + "，抓帧 " +
                              std::to_string(st.hostW) + "x" + std::to_string(st.hostH) + "，档位 " +
                              st.performance + "（上限 " + std::to_string(st.fpsForeground) + "fps）");
    return true;
}

}  // namespace

ImTextureID WebWallpaperTexture(const std::string& wantedDir, const std::string& kindStr,
                                const std::string& entryFile, int* outWidth, int* outHeight) {
    if (outWidth != nullptr) *outWidth = 0;
    if (outHeight != nullptr) *outHeight = 0;
    State& st = state();
    if (wantedDir.empty() || (kindStr != "scene" && kindStr != "web")) {
        if (st.active) stopWeb(st, "停止 WebView2 壁纸（切换背景）");
        if (!st.lastError.empty() || !st.failedKey.empty()) {
            st.lastError.clear();
            st.failedKey.clear();
            st.failedTick = 0;
        }
        return 0;
    }
    const Kind kind = kindStr == "web" ? Kind::Web : Kind::Scene;
    const std::string effectiveEntry =
        kind == Kind::Web ? (entryFile.empty() ? std::string("index.html") : entryFile) : std::string();
    const std::string wantedKey =
        kindStr + "|" + wantedDir + "|" + (kind == Kind::Web ? effectiveEntry : std::string());
    const uint64_t now = GetTickCount64();
    const bool haveGlContext = (wglGetCurrentContext() != nullptr);
    auto returnHeld = [&]() -> ImTextureID {
        if (st.texture == 0) return 0;
        if (outWidth != nullptr) *outWidth = st.texW;
        if (outHeight != nullptr) *outHeight = st.texH;
        return (ImTextureID)(intptr_t)st.texture;
    };

    // 启动/首次显示：优先使用上一次保存的画面，WebView2 加载期间先占位，避免闪默认背景。
    if (st.texture == 0 && !st.active && haveGlContext) {
        std::vector<unsigned char> cached;
        int cw = 0, ch = 0;
        if (WallpaperLastFrameLoad(wantedKey, &cached, &cw, &ch)) {
            GLuint tex = 0;
            glGenTextures(1, &tex);
            glBindTexture(GL_TEXTURE_2D, tex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, cw, ch, 0, GL_RGB, GL_UNSIGNED_BYTE, cached.data());
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            st.texture = tex;
            st.texW = cw;
            st.texH = ch;
            st.replaceTextureOnNextFrame = true;
            AppLog::info("WeWeb", "已载入上次壁纸画面 " + std::to_string(cw) + "x" + std::to_string(ch) + " 作为启动占位");
        }
    }

    if (st.active && st.key != wantedKey) {
        stopWeb(st, "切换 WebView2 壁纸");
        st.lastError.clear();
        st.failedKey.clear();
        st.failedTick = 0;
    }
    bool needStart = false;
    if (!st.active) {
        if (wantedKey == st.failedKey && now - st.failedTick < kRetryCooldownMs) return returnHeld();
        if (st.failedKey != wantedKey) {
            st.lastError.clear();
            st.failedKey.clear();
            st.failedTick = 0;
        }
        needStart = true;
    }
    // 注意：不因显示尺寸档位变化而重启 WebView2（全屏切换时重建宿主窗口/控制器会导致
    // 窗口 Z 序异常甚至崩溃）；抓帧尺寸在启动壁纸时按当时窗口大小选定并保持稳定。
    if (needStart) {
        std::string err;
        if (!startWeb(st, wantedDir, kind, effectiveEntry, &err)) {
            st.lastError = err;
            st.failedKey = wantedKey;
            st.failedTick = GetTickCount64();
            return returnHeld();
        }
    }
    tickWeb(st);
    if (st.restartRequested) {
        st.restartRequested = false;
        stopWeb(st, "显示区域变化或档位变化，重启 WebView2 壁纸以匹配新的像素尺寸");
        return returnHeld();
    }
    if (!st.active) return returnHeld();

    int w = 0;
    int h = 0;
    unsigned char* frameRgb = nullptr;
    if (haveGlContext) {
        std::lock_guard<std::mutex> lock(st.frameMutex);
        if (st.frameSeq != 0 && st.frameSeq != st.uploadedSeq && st.latestRgb != nullptr) {
            w = st.frameW;
            h = st.frameH;
            frameRgb = st.latestRgb;
            st.latestRgb = nullptr;
            st.uploadedSeq = st.frameSeq;
        }
    }
    if (frameRgb != nullptr && w > 0 && h > 0) {
        if (st.texture == 0 || st.replaceTextureOnNextFrame) {
            GLuint texture = 0;
            glGenTextures(1, &texture);
            glBindTexture(GL_TEXTURE_2D, texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, w, h, 0, GL_RGB, GL_UNSIGNED_BYTE, frameRgb);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            if (st.prevTexture != 0) {
                GLuint prev = st.prevTexture;
                glDeleteTextures(1, &prev);
                st.prevTexture = 0;
            }
            if (st.texture != 0) {
                st.prevTexture = st.texture;
                st.prevTexW = st.texW;
                st.prevTexH = st.texH;
                st.fadeStartTick = GetTickCount64();
            }
            st.texture = texture;
            st.texW = w;
            st.texH = h;
            st.replaceTextureOnNextFrame = false;
        } else {
            glBindTexture(GL_TEXTURE_2D, st.texture);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            if (w != st.texW || h != st.texH) {
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, w, h, 0, GL_RGB, GL_UNSIGNED_BYTE, frameRgb);
                st.texW = w;
                st.texH = h;
            } else {
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, frameRgb);
            }
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        }
        const uint64_t saveNow = GetTickCount64();
        if (st.lastCacheSaveTick == 0 || saveNow - st.lastCacheSaveTick >= 8000) {
            st.lastCacheSaveTick = saveNow;
            WallpaperLastFrameSaveAsync(st.key, frameRgb, w, h);
        }
        stbi_image_free(frameRgb);
    }
    if (st.texture == 0) return 0;
    if (outWidth != nullptr) *outWidth = st.texW;
    if (outHeight != nullptr) *outHeight = st.texH;
    return (ImTextureID)(intptr_t)st.texture;
}

void WebWallpaperSetSuspended(bool suspended) {
    State& st = state();
    if (st.suspended.load() == suspended) return;
    st.suspended.store(suspended);
    if (!st.active || !st.controllerReady || st.webview == nullptr || st.controller == nullptr) return;
    const uint64_t now = GetTickCount64();
    if (suspended) {
        if (st.screencastStarted) {
            auto* cb = new CallCompletedHandler(&st);
            st.webview->CallDevToolsProtocolMethod(L"Page.stopScreencast", L"{}", cb);
            cb->Release();
            st.screencastStarted = false;
        }
        {
            auto* cb = new CallCompletedHandler(&st);
            st.webview->CallDevToolsProtocolMethod(L"Page.setWebLifecycleState",
                                                   L"{\"state\":\"frozen\"}", cb);
            cb->Release();
        }
        st.controller->put_IsVisible(FALSE);
        if (st.hostWnd != nullptr) ShowWindow(st.hostWnd, SW_HIDE);
        st.pendingAck = false;
        AppLog::info("WeWeb", "暂停 WebView2 壁纸（窗口隐藏/最小化，停止抓帧并冻结页面）");
    } else {
        syncHostWindow(st);
        st.controller->put_IsVisible(TRUE);
        {
            auto* cb = new CallCompletedHandler(&st);
            st.webview->CallDevToolsProtocolMethod(L"Page.setWebLifecycleState",
                                                   L"{\"state\":\"active\"}", cb);
            cb->Release();
        }
        st.screencastDelayUntil = now + 300;
        st.screencastStarted = false;
        st.lastAckTick = 0;
        AppLog::info("WeWeb", "恢复 WebView2 壁纸渲染");
    }
}

void WebWallpaperSetTargetSize(int width, int height) {
    State& st = state();
    st.targetW.store(std::max(1, width));
    st.targetH.store(std::max(1, height));
}

void WebWallpaperSetForeground(bool foreground) {
    State& st = state();
    st.foreground = foreground;
}

bool WebWallpaperActive() { return state().active; }

std::string WebWallpaperStatusText() {
    State& st = state();
    if (st.active) {
        const char* kind = st.kind == Kind::Scene ? "场景" : "网页";
        if (st.firstFrameTick == 0) return std::string(kind) + "壁纸加载中…";
        return std::string(kind) + "壁纸运行中（约 30fps）";
    }
    if (!st.lastError.empty()) return "壁纸启动失败：" + st.lastError;
    return {};
}

std::string WebWallpaperLastError() { return state().lastError; }

std::string WebWallpaperStats() {
    State& st = state();
    std::lock_guard<std::mutex> lock(st.frameMutex);
    double fps = 0.0;
    if (st.frameTicks.size() >= 2) {
        const uint64_t span = st.frameTicks.back() - st.frameTicks.front();
        if (span > 0) fps = (double)(st.frameTicks.size() - 1) * 1000.0 / (double)span;
    }
    std::string s = "active=" + std::to_string(st.active ? 1 : 0);
    s += " kind=" + kindName(st.kind);
    s += " controllerReady=" + std::to_string(st.controllerReady ? 1 : 0);
    s += " frames=" + std::to_string(st.frameCount);
    s += " size=" + std::to_string(st.frameW) + "x" + std::to_string(st.frameH);
    s += " capture=" + std::to_string(st.hostW) + "x" + std::to_string(st.hostH);
    s += " fps=" + std::to_string(fps);
    s += " firstFrameMs=" +
         std::to_string(st.firstFrameTick != 0 ? (long long)(st.firstFrameTick - st.startTick) : -1);
    s += " avgDecodeMs=" +
         std::to_string(st.frameCount > 0 ? (double)st.totalDecodeMs / (double)st.frameCount : 0.0);
    s += " lastJpegBytes=" + std::to_string(st.lastJpegBytes);
    return s;
}

bool WebWallpaperLatestFrame(std::vector<unsigned char>* rgba, int* width, int* height,
                             uint64_t* seq) {
    State& st = state();
    if (!st.active) return false;
    std::lock_guard<std::mutex> lock(st.frameMutex);
    if (st.latestRgb == nullptr || st.frameW <= 0 || st.frameH <= 0) return false;
    if (rgba != nullptr) {
        const size_t count = (size_t)st.frameW * (size_t)st.frameH;
        rgba->resize(count * 4);
        for (size_t i = 0; i < count; ++i) {
            (*rgba)[i * 4 + 0] = st.latestRgb[i * 3 + 0];
            (*rgba)[i * 4 + 1] = st.latestRgb[i * 3 + 1];
            (*rgba)[i * 4 + 2] = st.latestRgb[i * 3 + 2];
            (*rgba)[i * 4 + 3] = 255;
        }
    }
    if (width != nullptr) *width = st.frameW;
    if (height != nullptr) *height = st.frameH;
    if (seq != nullptr) *seq = st.frameSeq;
    return true;
}

void WebWallpaperSetPerformance(const std::string& profile) {
    State& st = state();
    const std::string p = (profile == "saver" || profile == "high") ? profile : "balanced";
    if (p == st.performance) return;
    st.performance = p;
    st.fpsForeground = (p == "saver") ? 24 : 30;
    st.fpsBackground = (p == "saver") ? 12 : 15;
    if (st.active) st.profileRestart = true;
}

std::string WebWallpaperPerformance() { return state().performance; }

ImTextureID WebWallpaperPreviousTexture(int* outWidth, int* outHeight, float* alpha) {
    if (outWidth != nullptr) *outWidth = 0;
    if (outHeight != nullptr) *outHeight = 0;
    if (alpha != nullptr) *alpha = 1.0f;
    State& st = state();
    if (st.prevTexture == 0) return 0;
    const double t = (double)(GetTickCount64() - st.fadeStartTick) / 280.0;
    if (t >= 1.0) {
        GLuint prev = st.prevTexture;
        glDeleteTextures(1, &prev);
        st.prevTexture = 0;
        st.prevTexW = 0;
        st.prevTexH = 0;
        st.fadeStartTick = 0;
        return 0;
    }
    if (alpha != nullptr) *alpha = (float)t;
    if (outWidth != nullptr) *outWidth = st.prevTexW;
    if (outHeight != nullptr) *outHeight = st.prevTexH;
    return (ImTextureID)(intptr_t)st.prevTexture;
}

ImTextureID WebWallpaperLastTexture(int* outWidth, int* outHeight) {
    State& st = state();
    if (outWidth != nullptr) *outWidth = 0;
    if (outHeight != nullptr) *outHeight = 0;
    if (st.texture == 0) return 0;
    if (outWidth != nullptr) *outWidth = st.texW;
    if (outHeight != nullptr) *outHeight = st.texH;
    return (ImTextureID)(intptr_t)st.texture;
}

void WebWallpaperShutdown() {
    State& st = state();
    stopWeb(st, "");
    if (st.prevTexture != 0) {
        GLuint prev = st.prevTexture;
        glDeleteTextures(1, &prev);
        st.prevTexture = 0;
    }
    if (st.texture != 0) {
        GLuint texture = st.texture;
        glDeleteTextures(1, &texture);
        st.texture = 0;
        st.texW = 0;
        st.texH = 0;
    }
    st.lastError.clear();
    st.failedKey.clear();
    st.failedTick = 0;
}

}  // namespace Ui
