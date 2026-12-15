#pragma once

#include <functional>

#include <imgui/imgui.h>

#include <string>

// 菜单的控件层。页面代码只管设置项本身，这里统一负责排版和外观：
// 左边是标签，右边是控件，颜色一律取自当前主题，因此明暗主题、强调色和 HDR 映射都自动生效。
// 控件函数与 ImGui 同名同参，可以直接替换。
namespace MenuUi
{
enum class Tone
{
    Good,
    Warn,
    Bad,
    Info,
    Idle,
};

enum class Icon
{
    Reset,
    ChevronRight,
    ChevronDown,
};

// 由 menu_common.cpp 提供，把 SDR 颜色映射到当前输出（HDR 时需要）。
ImVec4 ToneMap(const ImVec4& color);

// 每帧开始绘制主菜单前调用。fontSize 是正文像素高度，bold 可以为空。
void BeginFrame(float scale, float fontSize, ImFont* bold);
float Scale();
float FontSize();

ImVec4 ToneColor(Tone tone);
ImU32 Accent(float alpha = 1.0f);
ImU32 OnAccent(float alpha = 1.0f);
ImU32 TextColor(float alpha = 1.0f);
ImU32 DimColor(float alpha = 1.0f);
ImU32 LineColor(float alpha = 1.0f);
ImU32 WithAlpha(ImU32 color, float alpha);

void PushBold(float relativeSize = 1.0f);
void PopBold();
void DrawIcon(ImDrawList* draw, Icon icon, ImVec2 center, float size, ImU32 color);

// 单一主题的页面不需要折叠：作用域内的折叠分组直接展开成小标题。
class ScopedFlat
{
  public:
    ScopedFlat();
    ~ScopedFlat();

  private:
    bool _previous;
};
bool IsFlat();

// 与 ImGui 同名同参的控件。
bool Checkbox(const char* label, bool* value);
bool SliderFloat(const char* label, float* value, float minimum, float maximum, const char* format = "%.3f",
                 ImGuiSliderFlags flags = 0);
bool SliderInt(const char* label, int* value, int minimum, int maximum, const char* format = "%d",
               ImGuiSliderFlags flags = 0);
bool InputInt(const char* label, int* value, int step = 1, int stepFast = 100, ImGuiInputTextFlags flags = 0);
bool BeginCombo(const char* label, const char* preview, ImGuiComboFlags flags = 0);
bool Combo(const char* label, int* current, const char* const items[], int count);
void SeparatorText(const char* label);
bool TreeNode(const char* label);

// 折叠分组的标题行，返回是否展开。
bool SectionHeader(const char* label, ImGuiTreeNodeFlags flags = 0);

// 说明文字。紧跟在一行设置之后时，问号画在该行标签旁边；否则跟在上一个控件后面。tip 需要已经翻译好。
void HelpMarker(const char* tip);

// 选项很少且互斥时用分段按钮，比下拉框少点一次。
bool Segmented(const char* label, int* current, const char* const items[], int count);

// 只读的一行，右侧是文字。
void ValueRow(const char* label, const char* value, Tone tone = Tone::Idle);

// 右侧是一个按钮的一行，按钮文字可以和标签不同。
bool ButtonRow(const char* label, const char* button);

// 右侧自己画控件的一行，width 是右侧可用宽度。
bool CustomRow(const char* label, const std::function<bool(float width)>& draw);

// 普通按钮。接在一行设置后面时自动和该行对齐。
bool Button(const char* label, ImVec2 size = ImVec2(0, 0));

// 重置图标按钮，id 只用来区分控件，不会显示。
bool ResetButton(const char* id);

bool PrimaryButton(const char* label, ImVec2 size = ImVec2(0, 0));
bool GhostButton(const char* label, ImVec2 size = ImVec2(0, 0));
bool Swatch(const char* id, const ImVec4& color, bool selected);

void NavGroup(const char* label);
bool NavItem(const char* label, bool selected, bool hasTone = false, Tone tone = Tone::Idle);

// 带色条的提示，用来代替原来铺满窗口的大字。
void Notice(Tone tone, const char* text);
} // namespace MenuUi
