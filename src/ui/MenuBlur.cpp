#include "ui/MenuBlur.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <vector>

#include <GLFW/glfw3.h>
#include <GL/glext.h>

#include <imgui.h>
#include <imgui_internal.h>
#include "imgui_impl_opengl3.h"

#include "util/AppLog.h"

namespace Ui {
namespace {

struct RectF {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    float r = 0.0f;
};

std::vector<RectF> gManualRects;

// 模糊参数（单位：全分辨率物理像素）。每个方向高斯标准差 9px，两遍合成后约 12.7px；
// 水平 pass 逐 texel 采样、垂直 pass 逐半分辨率 texel 采样，避免大间隔抽样产生重影。
const float kBlurSigmaPx = 9.0f;
const float kBlurStepXPx = 1.0f;
const float kBlurStepYPx = 2.0f;
const float kDimAmount = 0.70f;
// popup 投影半径 26px、强度 0.38 写在合成着色器里（单位同为帧缓冲像素）。

// 只用 glfwGetProcAddress 取需要的 GL 3.3 入口，不引入新库。
struct GL3 {
    PFNGLGENFRAMEBUFFERSPROC GenFramebuffers = nullptr;
    PFNGLDELETEFRAMEBUFFERSPROC DeleteFramebuffers = nullptr;
    PFNGLBINDFRAMEBUFFERPROC BindFramebuffer = nullptr;
    PFNGLFRAMEBUFFERTEXTURE2DPROC FramebufferTexture2D = nullptr;
    PFNGLCHECKFRAMEBUFFERSTATUSPROC CheckFramebufferStatus = nullptr;
    PFNGLCREATESHADERPROC CreateShader = nullptr;
    PFNGLSHADERSOURCEPROC ShaderSource = nullptr;
    PFNGLCOMPILESHADERPROC CompileShader = nullptr;
    PFNGLGETSHADERIVPROC GetShaderiv = nullptr;
    PFNGLGETSHADERINFOLOGPROC GetShaderInfoLog = nullptr;
    PFNGLDELETESHADERPROC DeleteShader = nullptr;
    PFNGLCREATEPROGRAMPROC CreateProgram = nullptr;
    PFNGLATTACHSHADERPROC AttachShader = nullptr;
    PFNGLLINKPROGRAMPROC LinkProgram = nullptr;
    PFNGLGETPROGRAMIVPROC GetProgramiv = nullptr;
    PFNGLGETPROGRAMINFOLOGPROC GetProgramInfoLog = nullptr;
    PFNGLUSEPROGRAMPROC UseProgram = nullptr;
    PFNGLDELETEPROGRAMPROC DeleteProgram = nullptr;
    PFNGLGETUNIFORMLOCATIONPROC GetUniformLocation = nullptr;
    PFNGLUNIFORM1IPROC Uniform1i = nullptr;
    PFNGLUNIFORM1FPROC Uniform1f = nullptr;
    PFNGLUNIFORM2FPROC Uniform2f = nullptr;
    PFNGLUNIFORM4FVPROC Uniform4fv = nullptr;
    PFNGLUNIFORM1FVPROC Uniform1fv = nullptr;
    PFNGLGENVERTEXARRAYSPROC GenVertexArrays = nullptr;
    PFNGLBINDVERTEXARRAYPROC BindVertexArray = nullptr;
    PFNGLDELETEVERTEXARRAYSPROC DeleteVertexArrays = nullptr;
    PFNGLGENBUFFERSPROC GenBuffers = nullptr;
    PFNGLBINDBUFFERPROC BindBuffer = nullptr;
    PFNGLBUFFERDATAPROC BufferData = nullptr;
    PFNGLDELETEBUFFERSPROC DeleteBuffers = nullptr;
    PFNGLENABLEVERTEXATTRIBARRAYPROC EnableVertexAttribArray = nullptr;
    PFNGLVERTEXATTRIBPOINTERPROC VertexAttribPointer = nullptr;
    PFNGLACTIVETEXTUREPROC ActiveTexture = nullptr;
};

struct BlurState {
    bool tried = false;
    bool ok = false;
    GL3 gl;
    GLuint sceneFbo = 0;   // main 层（全分辨率）
    GLuint sceneTex = 0;
    GLuint popupFbo = 0;   // popup 层（全分辨率，透明底）
    GLuint popupTex = 0;
    GLuint blurFboA = 0;
    GLuint blurTexA = 0;
    GLuint blurFboB = 0;
    GLuint blurTexB = 0;
    GLuint vao = 0;
    GLuint vbo = 0;
    GLuint blurProg = 0;
    GLuint compProg = 0;
    GLint blurTexLoc = -1;
    GLint blurDirLoc = -1;
    GLint blurRadiusLoc = -1;
    GLint blurStepPxLoc = -1;
    GLint blurSigmaLoc = -1;
    GLint blurWeightSumLoc = -1;
    GLint compSceneLoc = -1;
    GLint compBlurLoc = -1;
    GLint compPopupLoc = -1;
    GLint compHasBlurLoc = -1;
    GLint compHasPopupLoc = -1;
    GLint compDimLoc = -1;
    GLint compManualCountLoc = -1;
    GLint compManualRectsLoc = -1;
    GLint compManualRadiiLoc = -1;
    GLint compPopupCountLoc = -1;
    GLint compPopupRectsLoc = -1;
    GLint compPopupRadiiLoc = -1;
    GLint compSizeLoc = -1;
    int fbW = 0;
    int fbH = 0;
    int halfW = 0;
    int halfH = 0;
};

BlurState& state() {
    static BlurState s;
    return s;
}

template <typename T>
bool loadProc(T* out, const char* name) {
    *out = reinterpret_cast<T>(glfwGetProcAddress(name));
    return *out != nullptr;
}

bool loadGL3(GL3& gl, const char** failed) {
    if (!loadProc(&gl.GenFramebuffers, "glGenFramebuffers") ||
        !loadProc(&gl.DeleteFramebuffers, "glDeleteFramebuffers") ||
        !loadProc(&gl.BindFramebuffer, "glBindFramebuffer") ||
        !loadProc(&gl.FramebufferTexture2D, "glFramebufferTexture2D") ||
        !loadProc(&gl.CheckFramebufferStatus, "glCheckFramebufferStatus") ||
        !loadProc(&gl.CreateShader, "glCreateShader") ||
        !loadProc(&gl.ShaderSource, "glShaderSource") ||
        !loadProc(&gl.CompileShader, "glCompileShader") ||
        !loadProc(&gl.GetShaderiv, "glGetShaderiv") ||
        !loadProc(&gl.GetShaderInfoLog, "glGetShaderInfoLog") ||
        !loadProc(&gl.DeleteShader, "glDeleteShader") ||
        !loadProc(&gl.CreateProgram, "glCreateProgram") ||
        !loadProc(&gl.AttachShader, "glAttachShader") ||
        !loadProc(&gl.LinkProgram, "glLinkProgram") ||
        !loadProc(&gl.GetProgramiv, "glGetProgramiv") ||
        !loadProc(&gl.GetProgramInfoLog, "glGetProgramInfoLog") ||
        !loadProc(&gl.UseProgram, "glUseProgram") ||
        !loadProc(&gl.DeleteProgram, "glDeleteProgram") ||
        !loadProc(&gl.GetUniformLocation, "glGetUniformLocation") ||
        !loadProc(&gl.Uniform1i, "glUniform1i") ||
        !loadProc(&gl.Uniform1f, "glUniform1f") ||
        !loadProc(&gl.Uniform2f, "glUniform2f") ||
        !loadProc(&gl.Uniform4fv, "glUniform4fv") ||
        !loadProc(&gl.Uniform1fv, "glUniform1fv") ||
        !loadProc(&gl.GenVertexArrays, "glGenVertexArrays") ||
        !loadProc(&gl.BindVertexArray, "glBindVertexArray") ||
        !loadProc(&gl.DeleteVertexArrays, "glDeleteVertexArrays") ||
        !loadProc(&gl.GenBuffers, "glGenBuffers") ||
        !loadProc(&gl.BindBuffer, "glBindBuffer") ||
        !loadProc(&gl.BufferData, "glBufferData") ||
        !loadProc(&gl.DeleteBuffers, "glDeleteBuffers") ||
        !loadProc(&gl.EnableVertexAttribArray, "glEnableVertexAttribArray") ||
        !loadProc(&gl.VertexAttribPointer, "glVertexAttribPointer") ||
        !loadProc(&gl.ActiveTexture, "glActiveTexture")) {
        *failed = "glfwGetProcAddress(GL 3.3)";
        return false;
    }
    return true;
}

GLuint compileShader(GL3& gl, GLenum type, const char* source, const char** failed) {
    const GLuint shader = gl.CreateShader(type);
    if (shader == 0) {
        *failed = "glCreateShader";
        return 0;
    }
    gl.ShaderSource(shader, 1, &source, nullptr);
    gl.CompileShader(shader);
    GLint status = 0;
    gl.GetShaderiv(shader, GL_COMPILE_STATUS, &status);
    if (status == GL_FALSE) {
        char log[1024] = {};
        gl.GetShaderInfoLog(shader, (GLsizei)sizeof(log) - 1, nullptr, log);
        AppLog::warn("MenuBlur", std::string("着色器编译失败：") + log);
        gl.DeleteShader(shader);
        *failed = "shader compile";
        return 0;
    }
    return shader;
}

GLuint buildProgram(GL3& gl, const char* vsSource, const char* fsSource, const char** failed) {
    const GLuint vs = compileShader(gl, GL_VERTEX_SHADER, vsSource, failed);
    if (vs == 0) return 0;
    const GLuint fs = compileShader(gl, GL_FRAGMENT_SHADER, fsSource, failed);
    if (fs == 0) {
        gl.DeleteShader(vs);
        return 0;
    }
    const GLuint program = gl.CreateProgram();
    if (program == 0) {
        gl.DeleteShader(vs);
        gl.DeleteShader(fs);
        *failed = "glCreateProgram";
        return 0;
    }
    gl.AttachShader(program, vs);
    gl.AttachShader(program, fs);
    gl.LinkProgram(program);
    gl.DeleteShader(vs);
    gl.DeleteShader(fs);
    GLint status = 0;
    gl.GetProgramiv(program, GL_LINK_STATUS, &status);
    if (status == GL_FALSE) {
        char log[1024] = {};
        gl.GetProgramInfoLog(program, (GLsizei)sizeof(log) - 1, nullptr, log);
        AppLog::warn("MenuBlur", std::string("着色器链接失败：") + log);
        gl.DeleteProgram(program);
        *failed = "program link";
        return 0;
    }
    return program;
}

const char* kVertexShader =
    "#version 330 core\n"
    "layout (location = 0) in vec2 aPos;\n"
    "layout (location = 1) in vec2 aUV;\n"
    "out vec2 vUV;\n"
    "void main() { vUV = aUV; gl_Position = vec4(aPos, 0.0, 1.0); }\n";

// 可分离高斯：每遍按 tap 间距做完整采样（权重 exp 归一化），方向/半径/步长由 uniform 控制。
const char* kBlurShader =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 FragColor;\n"
    "uniform sampler2D uTex; uniform vec2 uDir; uniform int uRadius;\n"
    "uniform float uStepPx; uniform float uSigmaPx; uniform float uWeightSum;\n"
    "void main() {\n"
    "    vec3 sum = texture(uTex, vUV).rgb;\n"
    "    float inv = 1.0 / (uSigmaPx * uSigmaPx);\n"
    "    for (int i = 1; i <= uRadius; ++i) {\n"
    "        float x = float(i) * uStepPx;\n"
    "        float w = exp(-0.5 * x * x * inv);\n"
    "        vec2 off = uDir * float(i);\n"
    "        sum += (texture(uTex, vUV + off).rgb + texture(uTex, vUV - off).rgb) * w;\n"
    "    }\n"
    "    FragColor = vec4(sum / uWeightSum, 1.0);\n"
    "}\n";

// 合成：main 层按手绘矩形取清晰/模糊并压暗；popup 矩形外侧加柔和投影；
// 最后把 popup 层（透明磨砂玻璃 + 清晰文字）按 alpha 叠到最上面。
const char* kCompositeShader =
    "#version 330 core\n"
    "in vec2 vUV; out vec4 FragColor;\n"
    "uniform sampler2D uScene; uniform sampler2D uBlur; uniform sampler2D uPopup;\n"
    "uniform float uHasBlur; uniform float uHasPopup; uniform float uDim;\n"
    "uniform int uManualCount; uniform int uPopupCount;\n"
    "uniform vec4 uManualRects[8]; uniform float uManualRadii[8];\n"
    "uniform vec4 uPopupRects[8]; uniform float uPopupRadii[8];\n"
    "uniform vec2 uSize;\n"
    "float sdRoundBox(vec2 p, vec4 r, float rad) {\n"
    "    vec2 halfSize = r.zw * 0.5;\n"
    "    vec2 center = r.xy + halfSize;\n"
    "    float rr = min(rad, min(halfSize.x, halfSize.y));\n"
    "    vec2 q = abs(p - center) - (halfSize - vec2(rr));\n"
    "    return length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0) - rr;\n"
    "}\n"
    "void main() {\n"
    "    vec4 sharp = texture(uScene, vUV);\n"
    "    if (uHasBlur < 0.5) { FragColor = vec4(sharp.rgb, 1.0); return; }\n"
    "    vec2 p = vec2(vUV.x * uSize.x, (1.0 - vUV.y) * uSize.y);\n"
    "    float manualDist = 1.0e9;\n"
    "    for (int i = 0; i < 8; ++i) {\n"
    "        if (i >= uManualCount) break;\n"
    "        manualDist = min(manualDist, sdRoundBox(p, uManualRects[i], uManualRadii[i]));\n"
    "    }\n"
    "    float manualMask = 1.0 - smoothstep(-1.0, 2.0, manualDist);\n"
    "    vec3 blurred = texture(uBlur, vUV).rgb * uDim;\n"
    "    vec3 base = mix(blurred, sharp.rgb, manualMask);\n"
    "    if (uHasPopup > 0.5) {\n"
    "        float popupDist = 1.0e9;\n"
    "        for (int i = 0; i < 8; ++i) {\n"
    "            if (i >= uPopupCount) break;\n"
    "            popupDist = min(popupDist, sdRoundBox(p, uPopupRects[i], uPopupRadii[i]));\n"
    "        }\n"
    "        if (popupDist > 0.0) {\n"
    "            float t = clamp(popupDist / 26.0, 0.0, 1.0);\n"
    "            float shadow = 1.0 - smoothstep(0.0, 1.0, t);\n"
    "            base *= 1.0 - 0.38 * shadow * (1.0 - manualMask);\n"
    "        }\n"
    "    }\n"
    "    vec4 popup = vec4(0.0);\n"
    "    if (uHasPopup > 0.5) popup = texture(uPopup, vUV);\n"
    "    vec3 outRgb = popup.rgb * popup.a + base * (1.0 - popup.a);\n"
    "    FragColor = vec4(outRgb, 1.0);\n"
    "}\n";

GLuint makeTexture(int width, int height) {
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    return texture;
}

bool makeFramebuffer(GL3& gl, GLuint texture, GLuint* fbo) {
    gl.GenFramebuffers(1, fbo);
    if (*fbo == 0) return false;
    gl.BindFramebuffer(GL_FRAMEBUFFER, *fbo);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    const GLenum status = gl.CheckFramebufferStatus(GL_FRAMEBUFFER);
    gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    return status == GL_FRAMEBUFFER_COMPLETE;
}

void destroyTargets(BlurState& st) {
    if (st.sceneFbo != 0) st.gl.DeleteFramebuffers(1, &st.sceneFbo);
    if (st.popupFbo != 0) st.gl.DeleteFramebuffers(1, &st.popupFbo);
    if (st.blurFboA != 0) st.gl.DeleteFramebuffers(1, &st.blurFboA);
    if (st.blurFboB != 0) st.gl.DeleteFramebuffers(1, &st.blurFboB);
    if (st.sceneTex != 0) glDeleteTextures(1, &st.sceneTex);
    if (st.popupTex != 0) glDeleteTextures(1, &st.popupTex);
    if (st.blurTexA != 0) glDeleteTextures(1, &st.blurTexA);
    if (st.blurTexB != 0) glDeleteTextures(1, &st.blurTexB);
    st.sceneFbo = 0;
    st.popupFbo = 0;
    st.blurFboA = 0;
    st.blurFboB = 0;
    st.sceneTex = 0;
    st.popupTex = 0;
    st.blurTexA = 0;
    st.blurTexB = 0;
    st.fbW = 0;
    st.fbH = 0;
    st.halfW = 0;
    st.halfH = 0;
}

bool ensureTargets(BlurState& st, int fbW, int fbH) {
    if (st.sceneFbo != 0 && st.popupFbo != 0 && st.fbW == fbW && st.fbH == fbH) return true;
    destroyTargets(st);
    st.fbW = fbW;
    st.fbH = fbH;
    st.halfW = std::max(1, fbW / 2);
    st.halfH = std::max(1, fbH / 2);
    st.sceneTex = makeTexture(fbW, fbH);
    st.popupTex = makeTexture(fbW, fbH);
    st.blurTexA = makeTexture(st.halfW, st.halfH);
    st.blurTexB = makeTexture(st.halfW, st.halfH);
    if (st.sceneTex == 0 || st.popupTex == 0 || st.blurTexA == 0 || st.blurTexB == 0 ||
        !makeFramebuffer(st.gl, st.sceneTex, &st.sceneFbo) ||
        !makeFramebuffer(st.gl, st.popupTex, &st.popupFbo) ||
        !makeFramebuffer(st.gl, st.blurTexA, &st.blurFboA) ||
        !makeFramebuffer(st.gl, st.blurTexB, &st.blurFboB)) {
        destroyTargets(st);
        return false;
    }
    return true;
}

bool init(BlurState& st) {
    if (st.tried) return st.ok;
    st.tried = true;
    const char* failed = nullptr;
    if (!loadGL3(st.gl, &failed)) {
        AppLog::warn("MenuBlur", std::string("菜单景深后处理不可用：") + (failed ? failed : "?"));
        return false;
    }
    st.blurProg = buildProgram(st.gl, kVertexShader, kBlurShader, &failed);
    if (st.blurProg == 0) {
        AppLog::warn("MenuBlur", "菜单景深后处理不可用：模糊着色器创建失败");
        return false;
    }
    st.compProg = buildProgram(st.gl, kVertexShader, kCompositeShader, &failed);
    if (st.compProg == 0) {
        AppLog::warn("MenuBlur", "菜单景深后处理不可用：合成着色器创建失败");
        return false;
    }
    st.blurTexLoc = st.gl.GetUniformLocation(st.blurProg, "uTex");
    st.blurDirLoc = st.gl.GetUniformLocation(st.blurProg, "uDir");
    st.blurRadiusLoc = st.gl.GetUniformLocation(st.blurProg, "uRadius");
    st.blurStepPxLoc = st.gl.GetUniformLocation(st.blurProg, "uStepPx");
    st.blurSigmaLoc = st.gl.GetUniformLocation(st.blurProg, "uSigmaPx");
    st.blurWeightSumLoc = st.gl.GetUniformLocation(st.blurProg, "uWeightSum");
    st.compSceneLoc = st.gl.GetUniformLocation(st.compProg, "uScene");
    st.compBlurLoc = st.gl.GetUniformLocation(st.compProg, "uBlur");
    st.compPopupLoc = st.gl.GetUniformLocation(st.compProg, "uPopup");
    st.compHasBlurLoc = st.gl.GetUniformLocation(st.compProg, "uHasBlur");
    st.compHasPopupLoc = st.gl.GetUniformLocation(st.compProg, "uHasPopup");
    st.compDimLoc = st.gl.GetUniformLocation(st.compProg, "uDim");
    st.compManualCountLoc = st.gl.GetUniformLocation(st.compProg, "uManualCount");
    st.compManualRectsLoc = st.gl.GetUniformLocation(st.compProg, "uManualRects");
    st.compManualRadiiLoc = st.gl.GetUniformLocation(st.compProg, "uManualRadii");
    st.compPopupCountLoc = st.gl.GetUniformLocation(st.compProg, "uPopupCount");
    st.compPopupRectsLoc = st.gl.GetUniformLocation(st.compProg, "uPopupRects");
    st.compPopupRadiiLoc = st.gl.GetUniformLocation(st.compProg, "uPopupRadii");
    st.compSizeLoc = st.gl.GetUniformLocation(st.compProg, "uSize");
    const float quad[16] = {
        -1.0f, -1.0f, 0.0f, 0.0f,
        1.0f,  -1.0f, 1.0f, 0.0f,
        -1.0f, 1.0f,  0.0f, 1.0f,
        1.0f,  1.0f,  1.0f, 1.0f,
    };
    st.gl.GenVertexArrays(1, &st.vao);
    st.gl.GenBuffers(1, &st.vbo);
    if (st.vao == 0 || st.vbo == 0) {
        AppLog::warn("MenuBlur", "菜单景深后处理不可用：顶点缓冲创建失败");
        return false;
    }
    st.gl.BindVertexArray(st.vao);
    st.gl.BindBuffer(GL_ARRAY_BUFFER, st.vbo);
    st.gl.BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)sizeof(quad), quad, GL_STATIC_DRAW);
    st.gl.EnableVertexAttribArray(0);
    st.gl.VertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * (GLsizei)sizeof(float), (const void*)0);
    st.gl.EnableVertexAttribArray(1);
    st.gl.VertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * (GLsizei)sizeof(float),
                              (const void*)(2 * sizeof(float)));
    st.gl.BindVertexArray(0);
    st.ok = true;
    AppLog::info("MenuBlur", "菜单景深后处理已启用（FBO + 可分离高斯 + 弹窗玻璃分层）");
    return true;
}

float gaussianWeightSum(float stepPx, float sigmaPx, int radius) {
    const float inv = 1.0f / (sigmaPx * sigmaPx);
    float sum = 1.0f;
    for (int i = 1; i <= radius; ++i) {
        const float x = (float)i * stepPx;
        sum += 2.0f * std::exp(-0.5f * x * x * inv);
    }
    return sum;
}

// 属于弹窗层的窗口：只有真正的弹出层（Popup：模态/菜单/组合框下拉等，不含 Tooltip）才触发景深。
// Tooltip 只是鼠标悬停提示，不能把整屏模糊；当真正弹出层已经打开时，同时出现的 Tooltip 跟随弹窗层保持清晰。
void collectPopupWindows(ImGuiContext* g, std::vector<ImDrawList*>& popupWindowLists,
                         std::vector<ImGuiWindow*>& popupRoots) {
    if (g == nullptr) return;
    // 1) 真正的弹出根窗口（排除 Tooltip 窗口）
    for (int i = 0; i < g->Windows.Size; ++i) {
        ImGuiWindow* w = g->Windows[i];
        if (w == nullptr || !w->Active || w->Hidden) continue;
        if ((w->Flags & ImGuiWindowFlags_Popup) != 0 && (w->Flags & ImGuiWindowFlags_Tooltip) == 0) {
            popupRoots.push_back(w);
        }
    }
    if (popupRoots.empty()) return;
    // 2) 分层根集合 = 真弹窗根 + 当前出现的 Tooltip 根（tooltip 不进入 popupRoots，不参与投影矩形）
    std::vector<ImGuiWindow*> layerRoots = popupRoots;
    for (int i = 0; i < g->Windows.Size; ++i) {
        ImGuiWindow* w = g->Windows[i];
        if (w == nullptr || !w->Active || w->Hidden) continue;
        if ((w->Flags & ImGuiWindowFlags_Tooltip) != 0) layerRoots.push_back(w);
    }
    // 3) 收集分层 DrawList：真弹窗自身、tooltip 自身，以及它们的所有子窗口
    for (int i = 0; i < g->Windows.Size; ++i) {
        ImGuiWindow* w = g->Windows[i];
        if (w == nullptr || !w->Active || w->Hidden || w->DrawList == nullptr) continue;
        bool inPopupLayer = (w->Flags & ImGuiWindowFlags_Popup) != 0 &&
                            (w->Flags & ImGuiWindowFlags_Tooltip) == 0;
        if (!inPopupLayer && (w->Flags & ImGuiWindowFlags_Tooltip) != 0) inPopupLayer = true;
        if (!inPopupLayer && w->RootWindow != nullptr) {
            for (ImGuiWindow* root : layerRoots) {
                if (w->RootWindow == root) {
                    inPopupLayer = true;
                    break;
                }
            }
        }
        if (inPopupLayer) popupWindowLists.push_back(w->DrawList);
    }
}

// 复制 ImDrawData 的显示参数，只替换 CmdLists（不共享原 CmdLists 数组，避免改动原数据）。
void buildLayerDrawData(ImDrawData& out, const ImDrawData& src,
                        const std::vector<ImDrawList*>& lists, ImVector<ImTextureData*>* textures) {
    out.Valid = src.Valid;
    out.FrameCount = src.FrameCount;
    out.TotalVtxCount = 0;
    out.TotalIdxCount = 0;
    out.DisplayPos = src.DisplayPos;
    out.DisplaySize = src.DisplaySize;
    out.FramebufferScale = src.FramebufferScale;
    out.OwnerViewport = src.OwnerViewport;
    out.Textures = textures;
    for (ImDrawList* l : lists) {
        if (l == nullptr) continue;
        out.CmdLists.push_back(l);
        out.TotalVtxCount += l->VtxBuffer.Size;
        out.TotalIdxCount += l->IdxBuffer.Size;
    }
#ifndef IMGUI_DISABLE_OBSOLETE_FUNCTIONS
    out.CmdListsCount = out.CmdLists.Size;
#endif
}

}  // namespace

void MenuBlurBeginFrame() { gManualRects.clear(); }

void MenuBlurAddRect(float x, float y, float width, float height, float radius) {
    if (width <= 1.0f || height <= 1.0f) return;
    RectF r;
    r.x = x;
    r.y = y;
    r.w = width;
    r.h = height;
    r.r = radius;
    gManualRects.push_back(r);
}

bool MenuBlurRender(GLFWwindow* window, ImDrawData* drawData) {
    BlurState& st = state();
    if (!init(st)) return false;
    if (window == nullptr || drawData == nullptr) return false;
    int fbW = 0;
    int fbH = 0;
    glfwGetFramebufferSize(window, &fbW, &fbH);
    if (fbW <= 0 || fbH <= 0) return false;
    if (!ensureTargets(st, fbW, fbH)) {
        AppLog::warn("MenuBlur", "离屏纹理创建失败，退回直接绘制");
        st.ok = false;
        return false;
    }

    const float displayW = drawData->DisplaySize.x > 0.0f ? drawData->DisplaySize.x : (float)fbW;
    const float displayH = drawData->DisplaySize.y > 0.0f ? drawData->DisplaySize.y : (float)fbH;
    const float sx = (float)fbW / displayW;
    const float sy = (float)fbH / displayH;

    // 手绘菜单矩形（属于 main 层像素）：换算到帧缓冲像素，最多 8 个。
    RectF manualRects[8];
    int manualCount = 0;
    for (const RectF& m : gManualRects) {
        if (manualCount >= 8) break;
        RectF r;
        r.x = m.x * sx;
        r.y = m.y * sy;
        r.w = m.w * sx;
        r.h = m.h * sy;
        r.r = std::min(m.r * sx, std::min(r.w, r.h) * 0.5f);
        manualRects[manualCount++] = r;
    }

    // 按 DrawList 指针把 CmdLists 拆成 main / popup 两组；未知来源（背景/前景画布等）归 main。
    std::vector<ImDrawList*> popupWindowLists;
    std::vector<ImGuiWindow*> popupRoots;
    collectPopupWindows(ImGui::GetCurrentContext(), popupWindowLists, popupRoots);
    std::vector<ImDrawList*> mainLists;
    std::vector<ImDrawList*> popupLists;
    mainLists.reserve((size_t)drawData->CmdLists.Size);
    for (int i = 0; i < drawData->CmdLists.Size; ++i) {
        ImDrawList* dl = drawData->CmdLists[i];
        if (dl == nullptr) continue;
        const bool isPopupList =
            std::find(popupWindowLists.begin(), popupWindowLists.end(), dl) != popupWindowLists.end();
        if (isPopupList) popupLists.push_back(dl);
        else mainLists.push_back(dl);
    }

    // popup 窗口矩形：只统计真正的弹出根窗口（不含 Tooltip），最多 8 个。
    RectF popupRects[8];
    int popupRectCount = 0;
    for (ImGuiWindow* w : popupRoots) {
        if (popupRectCount >= 8) break;
        if (w->DrawList == nullptr ||
            std::find(popupLists.begin(), popupLists.end(), w->DrawList) == popupLists.end()) {
            continue;
        }
        if (w->Size.x < 4.0f || w->Size.y < 4.0f) continue;
        RectF r;
        r.x = w->Pos.x * sx;
        r.y = w->Pos.y * sy;
        r.w = w->Size.x * sx;
        r.h = w->Size.y * sy;
        const float rad = w->WindowRounding > 0.0f ? w->WindowRounding * sx : 0.0f;
        r.r = std::min(rad, std::min(r.w, r.h) * 0.5f);
        popupRects[popupRectCount++] = r;
    }

    const bool splitPopup = !popupLists.empty() && !mainLists.empty();
    bool legacyMask = false;
    if (!popupLists.empty() && mainLists.empty()) {
        // 异常兜底：所有 draw list 都被归到 popup 层，main 层将没有任何内容。
        // 回退到旧单层逻辑：整帧画进 sceneFbo，把 popup 矩形并入清晰遮罩，保证界面不消失。
        legacyMask = true;
        static bool loggedLegacy = false;
        if (!loggedLegacy) {
            loggedLegacy = true;
            AppLog::warn("MenuBlur", "弹窗分层异常（main 层为空），回退单层遮罩合成");
        }
    }
    if (!splitPopup) {
        mainLists.clear();
        for (int i = 0; i < drawData->CmdLists.Size; ++i) {
            if (drawData->CmdLists[i] != nullptr) mainLists.push_back(drawData->CmdLists[i]);
        }
    }

    // 清晰遮罩：普通情况只有手绘矩形；legacyMask 回退时把 popup 矩形也并入（合计上限 8）。
    RectF maskRects[8];
    int maskCount = 0;
    for (int i = 0; i < manualCount && maskCount < 8; ++i) maskRects[maskCount++] = manualRects[i];
    if (legacyMask) {
        for (int i = 0; i < popupRectCount && maskCount < 8; ++i) maskRects[maskCount++] = popupRects[i];
    }
    const bool hasPopupLayer = splitPopup;
    const int useManualCount = maskCount;
    const int usePopupCount = splitPopup ? popupRectCount : 0;
    const bool hasBlur = hasPopupLayer || useManualCount > 0;

    // 避免上一帧遗留的纹理绑定造成采样/渲染目标冲突。
    st.gl.ActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    st.gl.ActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    st.gl.ActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, 0);
    st.gl.ActiveTexture(GL_TEXTURE0);

    // 1) main 层画进全分辨率 A；有 popup 时再把 popup 层画进全分辨率 B（透明底）。
    st.gl.BindFramebuffer(GL_FRAMEBUFFER, st.sceneFbo);
    glViewport(0, 0, fbW, fbH);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0.039f, 0.039f, 0.047f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    if (splitPopup) {
        ImDrawData mainDD;
        buildLayerDrawData(mainDD, *drawData, mainLists, drawData->Textures);
        ImGui_ImplOpenGL3_RenderDrawData(&mainDD);
    } else {
        ImGui_ImplOpenGL3_RenderDrawData(drawData);
    }

    if (splitPopup) {
        st.gl.BindFramebuffer(GL_FRAMEBUFFER, st.popupFbo);
        glViewport(0, 0, fbW, fbH);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImDrawData popupDD;
        buildLayerDrawData(popupDD, *drawData, popupLists, nullptr);
        ImGui_ImplOpenGL3_RenderDrawData(&popupDD);
    }

    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);

    const int radiusX = (int)std::ceil(3.0f * kBlurSigmaPx / kBlurStepXPx);
    const int radiusY = (int)std::ceil(3.0f * kBlurSigmaPx / kBlurStepYPx);

    if (hasBlur) {
        // 2) 水平高斯：全分辨率 main 场景 -> 半分辨率 A（逐全分辨率 texel 采样）。
        st.gl.BindFramebuffer(GL_FRAMEBUFFER, st.blurFboA);
        glViewport(0, 0, st.halfW, st.halfH);
        st.gl.UseProgram(st.blurProg);
        st.gl.ActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, st.sceneTex);
        st.gl.Uniform1i(st.blurTexLoc, 0);
        st.gl.Uniform2f(st.blurDirLoc, kBlurStepXPx / (float)fbW, 0.0f);
        st.gl.Uniform1i(st.blurRadiusLoc, radiusX);
        st.gl.Uniform1f(st.blurStepPxLoc, kBlurStepXPx);
        st.gl.Uniform1f(st.blurSigmaLoc, kBlurSigmaPx);
        st.gl.Uniform1f(st.blurWeightSumLoc, gaussianWeightSum(kBlurStepXPx, kBlurSigmaPx, radiusX));
        st.gl.BindVertexArray(st.vao);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

        // 3) 垂直高斯：半分辨率 A -> 半分辨率 B（逐半分辨率 texel 采样）。
        st.gl.BindFramebuffer(GL_FRAMEBUFFER, st.blurFboB);
        glViewport(0, 0, st.halfW, st.halfH);
        glBindTexture(GL_TEXTURE_2D, st.blurTexA);
        st.gl.Uniform2f(st.blurDirLoc, 0.0f, kBlurStepYPx / (float)fbH);
        st.gl.Uniform1i(st.blurRadiusLoc, radiusY);
        st.gl.Uniform1f(st.blurStepPxLoc, kBlurStepYPx);
        st.gl.Uniform1f(st.blurSigmaLoc, kBlurSigmaPx);
        st.gl.Uniform1f(st.blurWeightSumLoc, gaussianWeightSum(kBlurStepYPx, kBlurSigmaPx, radiusY));
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }

    // 4) 合成到默认帧缓冲：
    //    base = mix(blurred * dim, sharpMain, 手绘矩形遮罩)；popup 矩形外侧叠加柔和投影；
    //    out.rgb = popup.rgb * popup.a + base * (1 - popup.a)，out.a = 1。
    st.gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, fbW, fbH);
    st.gl.UseProgram(st.compProg);
    st.gl.ActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, st.sceneTex);
    st.gl.Uniform1i(st.compSceneLoc, 0);
    st.gl.ActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, hasBlur ? st.blurTexB : st.sceneTex);
    st.gl.Uniform1i(st.compBlurLoc, 1);
    st.gl.ActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, st.popupTex);
    st.gl.Uniform1i(st.compPopupLoc, 2);
    st.gl.Uniform1f(st.compHasBlurLoc, hasBlur ? 1.0f : 0.0f);
    st.gl.Uniform1f(st.compHasPopupLoc, hasPopupLayer ? 1.0f : 0.0f);
    st.gl.Uniform1f(st.compDimLoc, kDimAmount);
    st.gl.Uniform2f(st.compSizeLoc, (float)fbW, (float)fbH);
    st.gl.Uniform1i(st.compManualCountLoc, useManualCount);
    if (useManualCount > 0) {
        float rectData[32] = {};
        float radii[8] = {};
        for (int i = 0; i < useManualCount; ++i) {
            rectData[i * 4 + 0] = maskRects[i].x;
            rectData[i * 4 + 1] = maskRects[i].y;
            rectData[i * 4 + 2] = maskRects[i].w;
            rectData[i * 4 + 3] = maskRects[i].h;
            radii[i] = maskRects[i].r;
        }
        st.gl.Uniform4fv(st.compManualRectsLoc, useManualCount, rectData);
        st.gl.Uniform1fv(st.compManualRadiiLoc, useManualCount, radii);
    }
    st.gl.Uniform1i(st.compPopupCountLoc, usePopupCount);
    if (usePopupCount > 0) {
        float rectData[32] = {};
        float radii[8] = {};
        for (int i = 0; i < usePopupCount; ++i) {
            rectData[i * 4 + 0] = popupRects[i].x;
            rectData[i * 4 + 1] = popupRects[i].y;
            rectData[i * 4 + 2] = popupRects[i].w;
            rectData[i * 4 + 3] = popupRects[i].h;
            radii[i] = popupRects[i].r;
        }
        st.gl.Uniform4fv(st.compPopupRectsLoc, usePopupCount, rectData);
        st.gl.Uniform1fv(st.compPopupRadiiLoc, usePopupCount, radii);
    }
    st.gl.BindVertexArray(st.vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    st.gl.BindVertexArray(0);
    st.gl.UseProgram(0);
    st.gl.ActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, 0);
    st.gl.ActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    st.gl.ActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    return true;
}

void MenuBlurShutdown() {
    BlurState& st = state();
    if (!st.tried) return;
    destroyTargets(st);
    if (st.vao != 0) st.gl.DeleteVertexArrays(1, &st.vao);
    if (st.vbo != 0) st.gl.DeleteBuffers(1, &st.vbo);
    if (st.blurProg != 0) st.gl.DeleteProgram(st.blurProg);
    if (st.compProg != 0) st.gl.DeleteProgram(st.compProg);
    st.vao = 0;
    st.vbo = 0;
    st.blurProg = 0;
    st.compProg = 0;
    st.ok = false;
}

}  // namespace Ui
