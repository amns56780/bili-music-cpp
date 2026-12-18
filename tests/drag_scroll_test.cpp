#include "ui/DragScroll.h"

#include <cassert>
#include <cmath>

static bool near(float a, float b) { return std::fabs(a - b) < 0.01f; }

int main() {
    using namespace Ui::DragScroll;
    const float top = 100.0f;
    const float bottom = 1100.0f;
    assert(near(ScrollVelocity(600.0f, top, bottom), 0.0f));
    assert(near(ScrollVelocity(bottom, top, bottom), kMaxSpeedPxPerSec));
    assert(near(ScrollVelocity(top, top, bottom), -kMaxSpeedPxPerSec));
    // 热区中点：depth = 0.5，平方后 0.25。
    assert(near(ScrollVelocity(bottom - 28.0f, top, bottom), 0.25f * kMaxSpeedPxPerSec));
    assert(near(ScrollVelocity(top + 28.0f, top, bottom), -0.25f * kMaxSpeedPxPerSec));
    // 离开视口或在边缘之外，不滚。
    assert(near(ScrollVelocity(top - 1.0f, top, bottom), 0.0f));
    assert(near(ScrollVelocity(bottom + 1.0f, top, bottom), 0.0f));
    // 越靠边越快。
    assert(ScrollVelocity(bottom - 5.0f, top, bottom) > ScrollVelocity(bottom - 40.0f, top, bottom));
    // 按时间计，不是按帧计。
    assert(near(ScrollDelta(bottom, top, bottom, 0.016f), kMaxSpeedPxPerSec * 0.016f));
    assert(near(ScrollDelta(bottom, top, bottom, 0.0f), 0.0f));
    // 卡顿帧的 dt 被封顶。
    assert(near(ScrollDelta(bottom, top, bottom, 5.0f), kMaxSpeedPxPerSec * kMaxFrameSeconds));
    assert(near(ScrollVelocity(500.0f, 100.0f, 100.0f), 0.0f));

    // 落点序号：insertionIndex 是“插到第几行之前”的删前坐标。
    assert(DestinationIndex(5, 5) == 5);   // 原位
    assert(DestinationIndex(5, 6) == 5);   // 原位之后 = 不动
    assert(DestinationIndex(5, 2) == 2);   // 往前拖
    assert(DestinationIndex(5, 9) == 8);   // 往后拖：先删源要 -1
    return 0;
}
