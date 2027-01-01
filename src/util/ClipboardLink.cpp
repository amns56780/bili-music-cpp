#include "util/ClipboardLink.h"

#include <cctype>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace util {

namespace {

bool isAlnumAscii(unsigned char c) { return std::isalnum(c) != 0; }

bool isBvIdChar(unsigned char c) { return isAlnumAscii(c); }

std::string lowerAscii(const std::string& text) {
    std::string out = text;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    }
    return out;
}

}  // namespace

std::string readClipboardText() {
    std::string out;
    bool opened = false;
    for (int attempt = 0; attempt < 4 && !opened; ++attempt) {
        opened = OpenClipboard(nullptr) != FALSE;
        if (!opened) Sleep(15);
    }
    if (!opened) return out;
    HANDLE data = GetClipboardData(CF_UNICODETEXT);
    if (data != nullptr) {
        const wchar_t* text = static_cast<const wchar_t*>(GlobalLock(data));
        if (text != nullptr) {
            const size_t length = wcslen(text);
            if (length > 0 && length < 1024 * 1024) {
                const int bytes = WideCharToMultiByte(CP_UTF8, 0, text, (int)length, nullptr, 0, nullptr, nullptr);
                if (bytes > 0) {
                    out.assign((size_t)bytes, '\0');
                    WideCharToMultiByte(CP_UTF8, 0, text, (int)length, out.data(), bytes, nullptr, nullptr);
                }
            }
            GlobalUnlock(data);
        }
    }
    CloseClipboard();
    return out;
}

std::string extractBvid(const std::string& text) {
    for (size_t i = 0; i + 12 <= text.size(); ++i) {
        if (i > 0 && isAlnumAscii((unsigned char)text[i - 1])) continue;
        if (!((text[i] == 'B' && text[i + 1] == 'V') || (text[i] == 'b' && text[i + 1] == 'v'))) continue;
        bool valid = true;
        for (size_t k = 2; k < 12; ++k) {
            if (!isBvIdChar((unsigned char)text[i + k])) {
                valid = false;
                break;
            }
        }
        if (!valid) continue;
        if (i + 12 < text.size() && isAlnumAscii((unsigned char)text[i + 12])) continue;
        std::string result = "BV" + text.substr(i + 2, 10);
        return result;
    }
    return {};
}

ClipboardVideoLink extractClipboardVideoLink(const std::string& text) {
    ClipboardVideoLink link;
    if (text.empty()) return link;
    link.bvid = extractBvid(text);
    if (!link.bvid.empty()) return link;
    const std::string lower = lowerAscii(text);
    size_t search = 0;
    while (true) {
        const size_t at = lower.find("b23.tv/", search);
        if (at == std::string::npos) break;
        size_t start = at + 7;
        size_t end = start;
        while (end < text.size() && (isAlnumAscii((unsigned char)text[end]) || text[end] == '_' || text[end] == '-')) {
            ++end;
        }
        if (end > start) {
            if (at >= 8 && lower.compare(at - 8, 8, "https://") == 0) {
                link.shortUrl = text.substr(at - 8, end - (at - 8));
            } else if (at >= 7 && lower.compare(at - 7, 7, "http://") == 0) {
                link.shortUrl = text.substr(at - 7, end - (at - 7));
            } else {
                link.shortUrl = "https://" + text.substr(at, end - at);
            }
            return link;
        }
        search = at + 7;
    }
    return link;
}

}  // namespace util