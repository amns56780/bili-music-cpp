#pragma once

#include <string>
#include <vector>

namespace net {

struct HttpResponse {
    int status = 0;
    std::string body;
    // 原始响应头（只收 Set-Cookie，扫码登录要靠它拿 SESSDATA 等 Cookie）
    std::vector<std::pair<std::string, std::string>> setCookies;  // name -> value
};

// 极简同步 HTTP GET（WinHTTP，无第三方依赖）。
// 所有调用都放在后台线程里跑，不要直接在 UI 线程调用。
// maxBytes：响应体上限（字节）。默认 8 MiB 只够 JSON 接口用；
// 下载音频必须传更大的值（Hi-Res 单曲动辄 20–60 MB），否则会被截断成半首歌。
bool httpGet(const std::string& url,
             const std::vector<std::pair<std::string, std::string>>& headers,
             HttpResponse* response, std::string* error,
             size_t maxBytes = 8u * 1024u * 1024u);

// 手动跟随 HTTP 3xx 重定向（WinHTTP 重定向策略设为 NEVER，逐跳读取 Location）。
// 用于解析 b23.tv 短链：finalUrl 为最终地址；body 仅保留非重定向响应的前 128 KiB，
// 供短链页面用 meta refresh/脚本二次跳转时兜底找 BV 号。返回是否成功拿到最终响应。
bool resolveRedirects(const std::string& url, std::string* finalUrl, std::string* body,
                      std::string* error, int maxHops = 6);

std::string urlEncode(const std::string& value);

}  // namespace net
