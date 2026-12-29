#include "util/AppLog.h"

#include <windows.h>

#include <cstdio>
#include <ctime>
#include <mutex>
#include <vector>

namespace {
constexpr int kMaxFiles = 10;
constexpr unsigned long long kMaxFileBytes = 1024ull * 1024ull;

std::mutex& writeMutex() {
    static std::mutex mutex;
    return mutex;
}

std::wstring logDirectory() {
    wchar_t buffer[32768] = {};
    const DWORD length = GetEnvironmentVariableW(L"USERPROFILE", buffer, 32768);
    const std::wstring base =
        length > 0 && length < 32768 ? std::wstring(buffer, length) : std::wstring(L".");
    return base + L"\\.bilimusic";
}

std::wstring archivePath(const std::wstring& directory, int index) {
    return directory + L"\\cpp-app." + std::to_wstring(index) + L".log";
}

unsigned long long fileSize(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return 0;
    ULARGE_INTEGER size{};
    size.LowPart = data.nFileSizeLow;
    size.HighPart = data.nFileSizeHigh;
    return size.QuadPart;
}

void keepTail(const std::wstring& path) {
    const unsigned long long size = fileSize(path);
    if (size <= kMaxFileBytes) return;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER offset{};
    offset.QuadPart = static_cast<LONGLONG>(size - kMaxFileBytes);
    std::vector<char> tail(static_cast<size_t>(kMaxFileBytes));
    DWORD got = 0;
    bool ok = SetFilePointerEx(file, offset, nullptr, FILE_BEGIN) &&
              ReadFile(file, tail.data(), static_cast<DWORD>(tail.size()), &got, nullptr) && got > 0;
    if (ok) {
        // 丢掉截断在行中间的残片，让旧日志从完整行开始。
        size_t start = 0;
        while (start < got && tail[start] != '\n') ++start;
        start = start < got ? start + 1 : 0;
        LARGE_INTEGER begin{};
        DWORD written = 0;
        ok = SetFilePointerEx(file, begin, nullptr, FILE_BEGIN) &&
             WriteFile(file, tail.data() + start, got - static_cast<DWORD>(start), &written, nullptr) &&
             static_cast<size_t>(written) == got - start;
        if (ok) SetEndOfFile(file);
    }
    CloseHandle(file);
}

void rotate(const std::wstring& directory) {
    const std::wstring current = directory + L"\\cpp-app.log";
    // 旧版是单文件无限追加，首次升级可能有几十 MB；只保留最近 1 MiB。
    keepTail(current);
    for (int i = kMaxFiles - 1; i >= 1; --i) {
        const std::wstring from = i == 1 ? current : archivePath(directory, i - 1);
        MoveFileExW(from.c_str(), archivePath(directory, i).c_str(), MOVEFILE_REPLACE_EXISTING);
    }
}

void write(const char* level, const std::string& tag, const std::string& message) {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_s(&local, &now);
    char timestamp[32];
    std::snprintf(timestamp, sizeof(timestamp), "%04d-%02d-%02d %02d:%02d:%02d",
                  local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min,
                  local.tm_sec);
    std::string line("[");
    line += timestamp;
    line += "] [";
    line += level;
    line += "] ";
    line += tag;
    line += ": ";
    line += message;
    line += '\n';
    if (line.size() > kMaxFileBytes) {
        line.resize(static_cast<size_t>(kMaxFileBytes - 1));
        line.back() = '\n';
    }

    std::lock_guard<std::mutex> lock(writeMutex());
    const std::wstring directory = logDirectory();
    CreateDirectoryW(directory.c_str(), nullptr);
    const std::wstring current = directory + L"\\cpp-app.log";
    const unsigned long long size = fileSize(current);
    if (size > 0 && (size >= kMaxFileBytes || line.size() > kMaxFileBytes - size)) {
        rotate(directory);
        if (fileSize(current) >= kMaxFileBytes) return;
    }
    HANDLE file = CreateFileW(current.c_str(), FILE_APPEND_DATA,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(file, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
    CloseHandle(file);
}
}  // namespace

namespace AppLog {
void info(const std::string& tag, const std::string& message) { write("I", tag, message); }
void warn(const std::string& tag, const std::string& message) { write("W", tag, message); }
void error(const std::string& tag, const std::string& message) { write("E", tag, message); }
}  // namespace AppLog
