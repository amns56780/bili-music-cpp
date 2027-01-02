// 第二阶段独立试验程序：验证 WebView2 + WebWallGL 渲染 Scene 与 Web，不进入正式构建。
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <nlohmann/json.hpp>

#include "ui/WebSceneWallpaper.h"

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: we_proto_test <projectDir> [seconds] [out.ppm]\n");
        return 2;
    }
    const std::string dir = argv[1];
    const int seconds = argc > 2 ? std::atoi(argv[2]) : 10;
    const std::string outPath = argc > 3 ? argv[3] : "we_proto_frame.ppm";
    std::printf("start proto: %s (seconds=%d)\n", dir.c_str(), seconds);
    std::fflush(stdout);
    std::string kind = "scene";
    std::string entry = "index.html";
    {
        std::ifstream in(std::filesystem::path(dir) / "project.json");
        if (in) {
            std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
            if (!j.is_discarded() && j.is_object()) {
                kind = j.value("type", std::string("scene"));
                entry = j.value("file", std::string("index.html"));
                if (kind != "scene" && kind != "web") kind = "scene";
            }
        }
    }
    if (const char* perf = std::getenv("BILIMUSIC_PROTO_PROFILE")) {
        Ui::WebWallpaperSetPerformance(perf);
    }
    int targetW = 0, targetH = 0;
    if (const char* t = std::getenv("BILIMUSIC_PROTO_TARGET")) {
        if (std::sscanf(t, "%dx%d", &targetW, &targetH) != 2) { targetW = 0; targetH = 0; }
    }
    if (targetW > 0 && targetH > 0) Ui::WebWallpaperSetTargetSize(targetW, targetH);
    int laterW = 0, laterH = 0;
    if (const char* t = std::getenv("BILIMUSIC_PROTO_TARGET_LATER")) {
        if (std::sscanf(t, "%dx%d", &laterW, &laterH) != 2) { laterW = 0; laterH = 0; }
    }
    const uint64_t laterAtMs = 5000;
    if (Ui::WebWallpaperTexture(dir, kind, entry) == 0 && !Ui::WebWallpaperActive()) {
        std::printf("WebWallpaperTexture start failed: %s\n", Ui::WebWallpaperLastError().c_str());
        return 1;
    }
    const uint64_t start = GetTickCount64();
    uint64_t lastStat = 0;
    while (GetTickCount64() - start < (uint64_t)seconds * 1000) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (laterW > 0 && GetTickCount64() - start >= laterAtMs) {
            Ui::WebWallpaperSetTargetSize(laterW, laterH);
            std::printf("switching target to %dx%d\n", laterW, laterH);
            std::fflush(stdout);
            laterW = 0;
        }
        Ui::WebWallpaperTexture(dir, kind, entry);
        const uint64_t now = GetTickCount64();
        if (now - start > lastStat + 2000) {
            lastStat = now;
            const std::string st = Ui::WebWallpaperStats();
            std::printf("t=%llu ms | %s\n", (unsigned long long)(now - start), st.c_str());
            std::fflush(stdout);
        }
        Sleep(4);
    }
    std::printf("FINAL: %s\n", Ui::WebWallpaperStats().c_str());
    std::fflush(stdout);
    std::vector<unsigned char> rgba;
    int w = 0;
    int h = 0;
    uint64_t seq = 0;
    if (Ui::WebWallpaperLatestFrame(&rgba, &w, &h, &seq)) {
        FILE* f = std::fopen(outPath.c_str(), "wb");
        if (f != nullptr) {
            std::fprintf(f, "P6\n%d %d\n255\n", w, h);
            std::vector<unsigned char> rgb((size_t)w * (size_t)h * 3);
            for (size_t i = 0; i < (size_t)w * (size_t)h; ++i) {
                rgb[i * 3 + 0] = rgba[i * 4 + 0];
                rgb[i * 3 + 1] = rgba[i * 4 + 1];
                rgb[i * 3 + 2] = rgba[i * 4 + 2];
            }
            std::fwrite(rgb.data(), 1, rgb.size(), f);
            std::fclose(f);
            std::printf("saved %s (%dx%d, seq=%llu)\n", outPath.c_str(), w, h,
                        (unsigned long long)seq);
        }
    } else {
        std::printf("no frame captured\n");
    }
    Ui::WebWallpaperShutdown();
    return 0;
}
