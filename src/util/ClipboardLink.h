#pragma once

#include <string>

namespace util {

struct ClipboardVideoLink {
    std::string bvid;      // 文案里直接出现的 BV 号
    std::string shortUrl;  // 需要跟随跳转才能拿到 BV 的 b23.tv 短链
};

// 读取 Windows 剪贴板文本（UTF-8）；空或失败返回空串。
std::string readClipboardText();

// 从任意分享文案里提取 BV 号或 b23.tv 短链；优先直接出现的 BV 号。
ClipboardVideoLink extractClipboardVideoLink(const std::string& text);

// 只提取 BV 号（大小写前缀都认，其余部分保持原样）。
std::string extractBvid(const std::string& text);

}  // namespace util