#pragma once

#include <algorithm>

// 拖动排序时的边缘自动滚动。纯数值函数，方便单独编译测试。
namespace Ui::DragScroll {

inline constexpr float kEdgePx = 56.0f;
inline constexpr float kMaxSpeedPxPerSec = 900.0f;
inline constexpr float kMaxFrameSeconds = 0.05f;

// 正值向列表末尾滚，负值向开头滚，0 表示不在热区。
inline float ScrollVelocity(float pointerY, float top, float bottom,
                            float edgePx = kEdgePx,
                            float maxSpeedPxPerSec = kMaxSpeedPxPerSec) {
    if (!(bottom > top) || edgePx <= 0.0f || maxSpeedPxPerSec <= 0.0f) return 0.0f;
    if (pointerY < top || pointerY > bottom) return 0.0f;
    const float topDepth = 1.0f - std::clamp((pointerY - top) / edgePx, 0.0f, 1.0f);
    const float bottomDepth = 1.0f - std::clamp((bottom - pointerY) / edgePx, 0.0f, 1.0f);
    if (topDepth <= 0.0f && bottomDepth <= 0.0f) return 0.0f;
    const float depth = std::max(topDepth, bottomDepth);
    const float speed = depth * depth * maxSpeedPxPerSec;
    return bottomDepth > topDepth ? speed : -speed;
}

inline float ScrollDelta(float pointerY, float top, float bottom, float deltaSeconds,
                         float edgePx = kEdgePx,
                         float maxSpeedPxPerSec = kMaxSpeedPxPerSec) {
    if (deltaSeconds <= 0.0f) return 0.0f;
    const float dt = std::min(deltaSeconds, kMaxFrameSeconds);
    return ScrollVelocity(pointerY, top, bottom, edgePx, maxSpeedPxPerSec) * dt;
}

// 拖动落点用“插到第几行之前”的 insertionIndex 表示：先删源、再插入。
// 返回松手后的最终下标（0 基）；原位或插到原位之后都是 fromIndex，即 no-op。
inline int DestinationIndex(int fromIndex, int insertionIndex) {
    if (fromIndex < 0) return insertionIndex;
    return insertionIndex > fromIndex ? insertionIndex - 1 : insertionIndex;
}

}  // namespace Ui::DragScroll
