// 第二阶段独立试验程序：验证 WebView2 + WebWallGL 渲染 Scene 与 CDP 抓帧，不进入正式构建。
#include <cstdio>
#include <cstdlib>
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
    if (!Ui::WebSceneProtoStart(dir)) {
        std::printf("WebSceneProtoStart failed\n");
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
        Ui::WebSceneProtoTick();
        const uint64_t now = GetTickCount64();
        if (now - start > lastStat + 2000) {
            lastStat = now;
            const std::string st = Ui::WebSceneProtoStats();
            std::printf("t=%llu ms | %s\n", (unsigned long long)(now - start), st.c_str());
            std::fflush(stdout);
        }
        Sleep(4);
    }
    std::printf("FINAL: %s\n", Ui::WebSceneProtoStats().c_str());
    std::fflush(stdout);
    std::vector<unsigned char> rgba;
    int w = 0;
    int h = 0;
    uint64_t seq = 0;
    if (Ui::WebSceneProtoLatestFrame(&rgba, &w, &h, &seq)) {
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
    Ui::WebSceneProtoShutdown();
    return 0;
}
