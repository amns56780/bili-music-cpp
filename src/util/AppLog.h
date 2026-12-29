#pragma once

#include <string>

// 极简实时日志：写入 %USERPROFILE%\.bilimusic\cpp-app.log；1 MiB 自动轮转，共保留 10 个文件。
// （和 Java 版共用 ~/.bilimusic 目录，方便对照排查）
namespace AppLog {

void info(const std::string& tag, const std::string& message);
void warn(const std::string& tag, const std::string& message);
void error(const std::string& tag, const std::string& message);

}  // namespace AppLog