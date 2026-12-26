#include "util/ShareLink.h"

#include <cstring>

#include "miniz.h"
#include "nlohmann/json.hpp"

namespace util {

namespace {

constexpr char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

std::string Base64UrlEncode(const std::vector<unsigned char>& data) {
    std::string out;
    for (size_t i = 0; i < data.size(); i += 3) {
        const unsigned value = ((unsigned)data[i] << 16) |
                               (i + 1 < data.size() ? (unsigned)data[i + 1] << 8 : 0) |
                               (i + 2 < data.size() ? (unsigned)data[i + 2] : 0);
        out.push_back(kDigits[(value >> 18) & 63]);
        out.push_back(kDigits[(value >> 12) & 63]);
        if (i + 1 < data.size()) out.push_back(kDigits[(value >> 6) & 63]);
        if (i + 2 < data.size()) out.push_back(kDigits[value & 63]);
    }
    return out;
}

int Base64UrlValue(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    return c == '-' ? 62 : c == '_' ? 63 : -1;
}

bool Base64UrlDecode(const std::string& text, std::vector<unsigned char>* out) {
    out->clear();
    unsigned buffer = 0;
    int bits = 0;
    for (char c : text) {
        if (c == '=' || c == '\n' || c == '\r' || c == ' ') continue;
        const int value = Base64UrlValue(c);
        if (value < 0) return false;
        buffer = (buffer << 6) | (unsigned)value;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out->push_back((unsigned char)((buffer >> bits) & 0xFF));
        }
    }
    return true;
}

bool DeflateZlib(const std::string& input, std::vector<unsigned char>* out) {
    mz_ulong size = mz_compressBound(input.size());
    out->resize(size);
    const int status = mz_compress2(out->data(), &size, (const unsigned char*)input.data(),
                                    (mz_ulong)input.size(), MZ_BEST_COMPRESSION);
    out->resize(size);
    return status == MZ_OK;
}

bool InflateWithBits(const std::vector<unsigned char>& input, int windowBits, std::string* out) {
    mz_stream stream{};
    if (mz_inflateInit2(&stream, windowBits) != MZ_OK) return false;
    out->clear();
    unsigned char chunk[8192];
    stream.next_in = (const unsigned char*)input.data();
    stream.avail_in = (unsigned)input.size();
    for (;;) {
        stream.next_out = chunk;
        stream.avail_out = (unsigned)sizeof(chunk);
        const int status = mz_inflate(&stream, MZ_NO_FLUSH);
        const size_t produced = sizeof(chunk) - stream.avail_out;
        out->append((const char*)chunk, produced);
        if (status == MZ_STREAM_END) break;
        if (status != MZ_OK && status != MZ_BUF_ERROR) {
            mz_inflateEnd(&stream);
            return false;
        }
        if (stream.avail_in == 0 && produced == 0) break;
    }
    mz_inflateEnd(&stream);
    return !out->empty();
}

bool InflateAny(const std::vector<unsigned char>& input, std::string* out) {
    return InflateWithBits(input, MZ_DEFAULT_WINDOW_BITS, out) ||
           (out->clear(), InflateWithBits(input, -MZ_DEFAULT_WINDOW_BITS, out));
}

std::string Trim(const std::string& text) {
    const size_t begin = text.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) return {};
    return text.substr(begin, text.find_last_not_of(" \t\r\n") - begin + 1);
}

}  // namespace

bool IsShareLink(const std::string& text) {
    return Trim(text).rfind(kShareLinkPrefix, 0) == 0;
}

std::string EncodeShareLink(const std::string& title, const std::vector<std::string>& bvids) {
    nlohmann::json payload{{"v", 1}, {"t", title}, {"s", nlohmann::json::array()}};
    for (const std::string& raw : bvids) {
        const std::string bvid = Trim(raw);
        if (!bvid.empty() && payload["s"].size() < kShareLinkMaxSongs) payload["s"].push_back(bvid);
    }
    std::vector<unsigned char> compressed;
    if (!DeflateZlib(payload.dump(), &compressed)) return {};
    return std::string(kShareLinkPrefix) + Base64UrlEncode(compressed);
}

bool DecodeShareLink(const std::string& text, SharedPlaylist* out) {
    if (out == nullptr) return false;
    const std::string trimmed = Trim(text);
    if (trimmed.rfind(kShareLinkPrefix, 0) != 0) return false;
    std::vector<unsigned char> compressed;
    std::string json;
    if (!Base64UrlDecode(trimmed.substr(std::strlen(kShareLinkPrefix)), &compressed) ||
        compressed.empty() || !InflateAny(compressed, &json)) return false;
    const nlohmann::json parsed = nlohmann::json::parse(json, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) return false;
    SharedPlaylist result;
    result.version = parsed.value("v", 1);
    result.title = parsed.value("t", std::string());
    if (!parsed.contains("s") || !parsed["s"].is_array()) return false;
    for (const auto& item : parsed["s"]) {
        if (!item.is_string()) continue;
        const std::string bvid = Trim(item.get<std::string>());
        if (!bvid.empty()) result.bvids.push_back(bvid);
    }
    if (result.bvids.empty()) return false;
    *out = std::move(result);
    return true;
}

}  // namespace util
