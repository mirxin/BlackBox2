#pragma once

#include <cstddef>

namespace cfxf::bridge {

/** 抓一次快照并渲染成给悬浮窗显示的文本；失败时文本本身说明原因。 */
[[nodiscard]] char* CaptureText(int maxBodies) noexcept;

void FreeText(char* text) noexcept;

}
