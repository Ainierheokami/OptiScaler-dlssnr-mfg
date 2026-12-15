#include "pch.h"
#include "menu_ui.h"
#include "Localization.h"

#include <Config.h>

#include <imgui/imgui_internal.h>

#include <algorithm>
#include <cmath>

namespace MenuUi
{
static float uiScale = 1.0f;
static float uiFontSize = 16.0f;
static ImFont* uiBold = nullptr;
static bool flat = false;

// 最近一行设置的标签位置，HelpMarker 用它把问号放到标签旁边。
struct LastRow
{
    ImGuiID window = 0;
    int frame = -1;
    float lineY = 0.0f;
    ImRect label;
};
static LastRow lastRow;

static float Px(float value) { return std::floor(value * uiScale + 0.5f); }

void BeginFrame(float scale, float fontSize, ImFont* bold)
{
    uiScale = scale;
    uiFontSize = fontSize;
    uiBold = bold;
}

float Scale() { return uiScale; }
float FontSize() { return uiFontSize; }

ImVec4 ToneColor(Tone tone)
{
    const bool light = Config::Instance()->LightTheme.value_or_default();

    switch (tone)
    {
    case Tone::Good:
        return ToneMap(light ? ImVec4(0.18f, 0.48f, 0.26f, 1.0f) : ImVec4(0.53f, 0.78f, 0.50f, 1.0f));
    case Tone::Warn:
        return ToneMap(light ? ImVec4(0.62f, 0.40f, 0.02f, 1.0f) : ImVec4(0.93f, 0.76f, 0.36f, 1.0f));
    case Tone::Bad:
        return ToneMap(light ? ImVec4(0.74f, 0.18f, 0.14f, 1.0f) : ImVec4(0.95f, 0.47f, 0.41f, 1.0f));
    case Tone::Info:
        return ImGui::GetStyleColorVec4(ImGuiCol_Text);
    case Tone::Idle:
    default:
        return ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    }
}

ImU32 Accent(float alpha) { return ImGui::GetColorU32(ImGuiCol_SliderGrabActive, alpha); }
ImU32 TextColor(float alpha) { return ImGui::GetColorU32(ImGuiCol_Text, alpha); }
ImU32 DimColor(float alpha) { return ImGui::GetColorU32(ImGuiCol_TextDisabled, alpha); }
ImU32 LineColor(float alpha) { return ImGui::GetColorU32(ImGuiCol_Separator, alpha); }

ImU32 WithAlpha(ImU32 color, float alpha)
{
    const auto a = static_cast<ImU32>(static_cast<float>(color >> IM_COL32_A_SHIFT) * std::clamp(alpha, 0.0f, 1.0f));
    return (color & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
}

ImU32 OnAccent(float alpha)
{
    // 强调色可以由用户自定，按亮度决定上面的字用深色还是浅色。浅色主题会把强调色压暗，所以门槛要更高。
    const auto config = Config::Instance();
    const float luminance = config->MenuAccentColorR.value_or_default() * 0.2126f +
                            config->MenuAccentColorG.value_or_default() * 0.7152f +
                            config->MenuAccentColorB.value_or_default() * 0.0722f;
    const float threshold = config->LightTheme.value_or_default() ? 0.70f : 0.45f;
    ImVec4 color = ToneMap(luminance > threshold ? ImVec4(0.09f, 0.07f, 0.06f, 1.0f) : ImVec4(0.98f, 0.97f, 0.95f, 1.0f));
    color.w = alpha;
    return ImGui::GetColorU32(color);
}

void PushBold(float relativeSize) { ImGui::PushFont(uiBold, std::round(uiFontSize * relativeSize)); }
void PopBold() { ImGui::PopFont(); }

void DrawIcon(ImDrawList* draw, Icon icon, ImVec2 c, float size, ImU32 color)
{
    const float stroke = std::max(1.0f, 1.5f * uiScale);
    const float r = size * 0.5f;

    switch (icon)
    {
    case Icon::ChevronRight:
        draw->PathLineTo(ImVec2(c.x - r * 0.45f, c.y - r));
        draw->PathLineTo(ImVec2(c.x + r * 0.55f, c.y));
        draw->PathLineTo(ImVec2(c.x - r * 0.45f, c.y + r));
        draw->PathStroke(color, 0, stroke);
        break;
    case Icon::ChevronDown:
        draw->PathLineTo(ImVec2(c.x - r, c.y - r * 0.45f));
        draw->PathLineTo(ImVec2(c.x, c.y + r * 0.55f));
        draw->PathLineTo(ImVec2(c.x + r, c.y - r * 0.45f));
        draw->PathStroke(color, 0, stroke);
        break;
    case Icon::Reset:
    {
        // 逆时针的圆弧，末端带箭头
        draw->PathArcTo(c, r, IM_PI * -0.78f, IM_PI * 0.88f, 20);
        draw->PathStroke(color, 0, stroke);
        const ImVec2 tip(c.x + std::cos(IM_PI * -0.78f) * r, c.y + std::sin(IM_PI * -0.78f) * r);
        const float h = r * 0.75f;
        draw->AddTriangleFilled(ImVec2(tip.x - h * 0.75f, tip.y - h * 0.55f), ImVec2(tip.x + h * 0.55f, tip.y + h * 0.1f),
                                ImVec2(tip.x - h * 0.65f, tip.y + h * 0.75f), color);
        break;
    }
    }
}

ScopedFlat::ScopedFlat() : _previous(flat) { flat = true; }
ScopedFlat::~ScopedFlat() { flat = _previous; }
bool IsFlat() { return flat; }

// ---------------------------------------------------------------------------------------------
// 行布局

struct Row
{
    ImGuiWindow* window = nullptr;
    bool split = false; // true：左标签右控件；false：控件在前、标签在后，用于弹窗、小窗口和很窄的列
    ImVec2 origin;
    float height = 0.0f;
    float controlX = 0.0f;
    float controlWidth = 0.0f;
    const char* labelEnd = nullptr;
};

static bool BeginRow(const char* label, Row& row, bool narrowControl = false)
{
    row.window = ImGui::GetCurrentWindow();
    if (row.window->SkipItems)
        return false;

    row.labelEnd = ImGui::FindRenderedTextEnd(label);
    const bool hasLabel = row.labelEnd != label;

    // 自动高度的子窗口也带 AlwaysAutoResize，但宽度是确定的，照样可以分左右两栏。
    const bool child = (row.window->Flags & ImGuiWindowFlags_ChildWindow) != 0;
    const bool fixedWidth = (row.window->Flags & ImGuiWindowFlags_Popup) == 0 &&
                            (child || (row.window->Flags & ImGuiWindowFlags_AlwaysAutoResize) == 0);

    // 接在上一个控件后面时，按换行以后的整行宽度判断。
    float available = ImGui::GetContentRegionAvail().x;
    if (row.window->DC.IsSameLine)
        available += row.window->DC.CursorPos.x - (row.window->Pos.x - row.window->Scroll.x + row.window->DC.Indent.x +
                                                   row.window->DC.ColumnsOffset.x);
    row.split = hasLabel && fixedWidth && available >= Px(300);

    const float frame = ImGui::GetFrameHeight();

    if (!row.split)
    {
        row.origin = row.window->DC.CursorPos;
        row.height = frame;
        row.controlX = row.origin.x;
        row.controlWidth = ImGui::CalcItemWidth();
        return true;
    }

    // 原来并排放的选项在这里各占一行，否则标签和控件会对不上。
    if (row.window->DC.IsSameLine)
        ImGui::NewLine();
    available = ImGui::GetContentRegionAvail().x;

    row.origin = row.window->DC.CursorPos;
    const float right = row.origin.x + available;
    const float left = std::min(row.window->WorkRect.Min.x, row.origin.x);
    row.controlX = std::floor(right - (right - left) * 0.60f);

    const float wrap = row.controlX - row.origin.x - Px(28);
    const ImVec2 text = ImGui::CalcTextSize(label, row.labelEnd, false, wrap);
    row.height = std::max(std::max(Px(36), frame + Px(8)), text.y + Px(14));
    row.controlWidth = std::min(right - row.controlX, narrowControl ? Px(160) : Px(380));

    const ImVec2 textPos(row.origin.x, row.origin.y + std::floor((row.height - text.y) * 0.5f));
    ImGui::RenderTextWrapped(textPos, label, row.labelEnd, wrap);
    row.window->DrawList->AddLine(ImVec2(row.origin.x, row.origin.y + row.height),
                                  ImVec2(right, row.origin.y + row.height), LineColor(0.45f), 1.0f);

    lastRow.window = row.window->ID;
    lastRow.frame = ImGui::GetFrameCount();
    lastRow.label = ImRect(textPos, ImVec2(textPos.x + text.x, textPos.y + text.y));
    return true;
}

// 占位，让后面的 SameLine 接在控件右侧并与本行文字对齐。
static void LayoutRow(const Row& row, float controlEnd)
{
    const float baseline = std::floor((row.height - ImGui::GetFontSize()) * 0.5f);
    ImGui::ItemSize(ImVec2(controlEnd - row.origin.x, row.height), baseline);
    lastRow.lineY = row.window->DC.CursorPosPrevLine.y;
}

// 在行内放一个现成的 ImGui 控件：先排好这一行，再画控件，最后恢复排版状态。
template <typename Draw> static auto InRow(const char* label, const Row& row, Draw draw)
{
    const std::string hidden = std::string("##") + label;
    LayoutRow(row, row.controlX + row.controlWidth);

    ImGuiWindow* window = row.window;
    const ImVec2 cursor = window->DC.CursorPos, previous = window->DC.CursorPosPrevLine, extent = window->DC.CursorMaxPos;
    const ImVec2 line = window->DC.CurrLineSize, previousLine = window->DC.PrevLineSize;
    const float baseline = window->DC.CurrLineTextBaseOffset, previousBaseline = window->DC.PrevLineTextBaseOffset;
    window->DC.CursorPos =
        ImVec2(row.controlX, row.origin.y + std::floor((row.height - ImGui::GetFrameHeight()) * 0.5f));
    window->DC.CurrLineSize = ImVec2(0, 0);
    window->DC.CurrLineTextBaseOffset = 0.0f;
    window->DC.IsSameLine = false;

    ImGui::SetNextItemWidth(row.controlWidth);
    const auto result = draw(hidden.c_str());

    window->DC.CursorPos = cursor;
    window->DC.CursorPosPrevLine = previous;
    window->DC.CursorMaxPos = extent;
    window->DC.CurrLineSize = line;
    window->DC.PrevLineSize = previousLine;
    window->DC.CurrLineTextBaseOffset = baseline;
    window->DC.PrevLineTextBaseOffset = previousBaseline;
    window->DC.IsSameLine = false;
    window->DC.IsSetPos = false;
    return result;
}

// ---------------------------------------------------------------------------------------------
// 控件

bool Checkbox(const char* label, bool* value)
{
    Row row;
    if (!BeginRow(label, row))
        return false;

    ImGuiWindow* window = row.window;
    const ImGuiID id = window->GetID(label);
    const float switchHeight = std::floor(ImGui::GetFontSize() * 1.15f);
    const float switchWidth = std::floor(switchHeight * 1.85f);
    const float gap = Px(10);

    const char* side = row.split ? (*value ? MENU_TEXT("On", u8"开启") : MENU_TEXT("Off", u8"关闭")) : label;
    const char* sideEnd = row.split ? nullptr : row.labelEnd;
    const ImVec2 sideSize = ImGui::CalcTextSize(side, sideEnd);
    // 状态文字按较宽的一个占位，切换时右侧的按钮不会移动
    const float sideWidth = row.split ? std::max(ImGui::CalcTextSize(MENU_TEXT("On", u8"开启")).x,
                                                 ImGui::CalcTextSize(MENU_TEXT("Off", u8"关闭")).x)
                                      : sideSize.x;
    const float end = row.controlX + switchWidth + (sideWidth > 0.0f ? gap + sideWidth : 0.0f);

    LayoutRow(row, end);
    const ImRect bb(row.origin, ImVec2(end, row.origin.y + row.height));
    if (!ImGui::ItemAdd(bb, id))
        return false;

    bool hovered = false, held = false;
    const bool pressed = ImGui::ButtonBehavior(bb, id, &hovered, &held);
    if (pressed)
    {
        *value = !*value;
        ImGui::MarkItemEdited(id);
    }
    ImGui::RenderNavCursor(bb, id);

    const ImVec2 p(row.controlX, row.origin.y + std::floor((row.height - switchHeight) * 0.5f));
    const float radius = switchHeight * 0.5f;
    const bool on = *value;
    const ImU32 track = on ? Accent(hovered ? 1.0f : 0.92f) : ImGui::GetColorU32(hovered ? ImGuiCol_ButtonHovered : ImGuiCol_Button);
    window->DrawList->AddRectFilled(p, ImVec2(p.x + switchWidth, p.y + switchHeight), track, radius);
    if (!on)
        window->DrawList->AddRect(p, ImVec2(p.x + switchWidth, p.y + switchHeight), ImGui::GetColorU32(ImGuiCol_Border), radius);
    window->DrawList->AddCircleFilled(ImVec2(on ? p.x + switchWidth - radius : p.x + radius, p.y + radius),
                                      radius - Px(3), on ? ImGui::GetColorU32(ToneMap(ImVec4(0.98f, 0.97f, 0.95f, 1.0f))) : DimColor(),
                                      24);

    if (sideWidth > 0.0f)
        window->DrawList->AddText(ImVec2(p.x + switchWidth + gap, row.origin.y + std::floor((row.height - sideSize.y) * 0.5f)),
                                  row.split && !on ? DimColor() : TextColor(), side, sideEnd);
    return pressed;
}

static bool SliderScalar(const char* label, ImGuiDataType type, void* value, const void* minimum, const void* maximum,
                         const char* format, ImGuiSliderFlags flags)
{
    Row row;
    if (!BeginRow(label, row))
        return false;

    ImGuiContext& g = *ImGui::GetCurrentContext();
    ImGuiWindow* window = row.window;
    const ImGuiID id = window->GetID(label);
    const float frame = ImGui::GetFrameHeight();

    char text[64];
    const char* textEnd = text + ImGui::DataTypeFormatString(text, IM_ARRAYSIZE(text), type, value, format);
    const ImVec2 textSize = ImGui::CalcTextSize(text, textEnd);
    const float valueWidth = std::max(Px(58), textSize.x + Px(14));

    const float controlEnd = row.controlX + row.controlWidth;
    const ImRect control(ImVec2(row.controlX, row.origin.y + std::floor((row.height - frame) * 0.5f)),
                         ImVec2(controlEnd, row.origin.y + std::floor((row.height + frame) * 0.5f)));
    const ImRect track(control.Min, ImVec2(controlEnd - valueWidth, control.Max.y));
    const ImVec2 sideSize = row.split ? ImVec2(0, 0) : ImGui::CalcTextSize(label, row.labelEnd);
    const float end = controlEnd + (sideSize.x > 0.0f ? Px(8) + sideSize.x : 0.0f);

    LayoutRow(row, end);
    const ImRect bb(row.origin, ImVec2(end, row.origin.y + row.height));
    if (!ImGui::ItemAdd(bb, id, &control, ImGuiItemFlags_Inputable))
        return false;

    const bool hovered = ImGui::ItemHoverable(control, id, g.LastItemData.ItemFlags);
    const bool overValue = hovered && g.IO.MousePos.x >= track.Max.x;
    bool editing = ImGui::TempInputIsActive(id);

    if (!editing)
    {
        const bool clicked = hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left, ImGuiInputFlags_None, id);
        const bool activate = clicked || g.NavActivateId == id;
        if (activate && clicked)
            ImGui::SetKeyOwner(ImGuiKey_MouseLeft, id);

        // 点击右侧的数字可以直接输入，Ctrl+点击滑条也保留
        if (activate && ((clicked && (overValue || g.IO.KeyCtrl)) ||
                         (g.NavActivateId == id && (g.NavActivateFlags & ImGuiActivateFlags_PreferInput))))
            editing = true;

        if (activate && !editing)
        {
            ImGui::SetActiveID(id, window);
            ImGui::SetFocusID(id, window);
            ImGui::FocusWindow(window);
            g.ActiveIdUsingNavDirMask |= (1 << ImGuiDir_Left) | (1 << ImGuiDir_Right);
        }
    }

    if (editing)
    {
        const bool clamp = (flags & ImGuiSliderFlags_ClampOnInput) != 0;
        return ImGui::TempInputScalar(control, id, label, type, value, format, clamp ? minimum : nullptr,
                                      clamp ? maximum : nullptr);
    }

    ImRect grab;
    const bool changed = ImGui::SliderBehavior(track, id, type, value, minimum, maximum, format, flags, &grab);
    if (changed)
        ImGui::MarkItemEdited(id);

    const bool active = g.ActiveId == id;
    const float y = std::floor((track.Min.y + track.Max.y) * 0.5f);
    const float thickness = Px(4);
    const float radius = Px(active || hovered ? 8 : 7);
    const float x = grab.Max.x > grab.Min.x ? (grab.Min.x + grab.Max.x) * 0.5f : track.Min.x + radius;

    window->DrawList->AddRectFilled(ImVec2(track.Min.x, y - thickness * 0.5f), ImVec2(track.Max.x, y + thickness * 0.5f),
                                    ImGui::GetColorU32(ImGuiCol_Button), thickness);
    // 正负都有的范围从 0 的位置开始填色，0 就不会看起来像“开了一半”。
    float from = track.Min.x;
    const double low = type == ImGuiDataType_Float ? *static_cast<const float*>(minimum) : *static_cast<const int*>(minimum);
    const double high = type == ImGuiDataType_Float ? *static_cast<const float*>(maximum) : *static_cast<const int*>(maximum);
    if (low < 0.0 && high > 0.0 && (flags & ImGuiSliderFlags_Logarithmic) == 0)
    {
        const float half = (grab.Max.x - grab.Min.x) * 0.5f + 2.0f;
        from = track.Min.x + half + (track.GetWidth() - half * 2.0f) * static_cast<float>(-low / (high - low));
        window->DrawList->AddLine(ImVec2(from, y - Px(5)), ImVec2(from, y + Px(5)), LineColor(), 1.0f);
    }
    window->DrawList->AddRectFilled(ImVec2(std::min(from, x), y - thickness * 0.5f),
                                    ImVec2(std::max(from, x), y + thickness * 0.5f), Accent(), thickness);
    window->DrawList->AddCircleFilled(ImVec2(x, y), radius + Px(1), ImGui::GetColorU32(ImGuiCol_WindowBg), 28);
    window->DrawList->AddCircleFilled(ImVec2(x, y), radius,
                                      ImGui::GetColorU32(ToneMap(ImVec4(0.96f, 0.94f, 0.90f, 1.0f))), 28);
    window->DrawList->AddCircle(ImVec2(x, y), radius, Accent(active ? 1.0f : 0.55f), 28, std::max(1.0f, 1.25f * uiScale));
    ImGui::RenderNavCursor(control, id);

    if (changed)
        textEnd = text + ImGui::DataTypeFormatString(text, IM_ARRAYSIZE(text), type, value, format);
    const ImVec2 finalSize = ImGui::CalcTextSize(text, textEnd);
    const float textY = row.origin.y + std::floor((row.height - finalSize.y) * 0.5f);
    window->DrawList->AddText(ImVec2(controlEnd - finalSize.x, textY), overValue ? Accent() : TextColor(), text, textEnd);
    if (overValue)
        ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);

    if (sideSize.x > 0.0f)
        window->DrawList->AddText(ImVec2(controlEnd + Px(8), textY), TextColor(), label, row.labelEnd);
    return changed;
}

bool SliderFloat(const char* label, float* value, float minimum, float maximum, const char* format, ImGuiSliderFlags flags)
{
    return SliderScalar(label, ImGuiDataType_Float, value, &minimum, &maximum, format, flags);
}

bool SliderInt(const char* label, int* value, int minimum, int maximum, const char* format, ImGuiSliderFlags flags)
{
    return SliderScalar(label, ImGuiDataType_S32, value, &minimum, &maximum, format, flags);
}

bool InputInt(const char* label, int* value, int step, int stepFast, ImGuiInputTextFlags flags)
{
    Row row;
    if (!BeginRow(label, row, true))
        return false;
    if (!row.split)
        return ImGui::InputInt(label, value, step, stepFast, flags);
    return InRow(label, row, [&](const char* id) { return ImGui::InputInt(id, value, step, stepFast, flags); });
}

bool BeginCombo(const char* label, const char* preview, ImGuiComboFlags flags)
{
    Row row;
    if (!BeginRow(label, row))
        return false;

    const auto draw = [&](const char* id)
    {
        const ImVec2 position = ImGui::GetCursorScreenPos();
        const float width = row.controlWidth;
        const bool open = ImGui::BeginCombo(id, preview, flags | ImGuiComboFlags_NoArrowButton);
        // 弹出后当前窗口已经是下拉列表，箭头仍画在原来的窗口里
        const float frame = row.window->FontRefSize + ImGui::GetStyle().FramePadding.y * 2.0f;
        DrawIcon(row.window->DrawList, Icon::ChevronDown, ImVec2(position.x + width - Px(16), position.y + frame * 0.5f),
                 Px(9), DimColor());
        return open;
    };

    if (!row.split)
        return draw(label);
    return InRow(label, row, draw);
}

bool Combo(const char* label, int* current, const char* const items[], int count)
{
    const char* preview = *current >= 0 && *current < count ? items[*current] : "";
    if (!BeginCombo(label, preview))
        return false;

    bool changed = false;
    for (int i = 0; i < count; ++i)
    {
        ImGui::PushID(i);
        if (ImGui::Selectable(items[i], *current == i) && *current != i)
        {
            *current = i;
            changed = true;
        }
        if (*current == i)
            ImGui::SetItemDefaultFocus();
        ImGui::PopID();
    }
    ImGui::EndCombo();
    return changed;
}

bool Segmented(const char* label, int* current, const char* const items[], int count)
{
    Row row;
    if (!BeginRow(label, row))
        return false;

    ImGuiWindow* window = row.window;
    const float frame = ImGui::GetFrameHeight();
    float cell = Px(62);
    for (int i = 0; i < count; ++i)
        cell = std::max(cell, ImGui::CalcTextSize(items[i]).x + Px(22));
    cell = std::min(cell, std::floor((row.origin.x + ImGui::GetContentRegionAvail().x - row.controlX) / count));

    const ImVec2 p(row.controlX, row.origin.y + std::floor((row.height - frame) * 0.5f));
    const float rounding = ImGui::GetStyle().FrameRounding;
    LayoutRow(row, row.controlX + cell * count);

    window->DrawList->AddRectFilled(p, ImVec2(p.x + cell * count, p.y + frame), ImGui::GetColorU32(ImGuiCol_FrameBg), rounding);

    bool changed = false;
    const ImGuiID base = window->GetID(label);
    for (int i = 0; i < count; ++i)
    {
        const ImRect bb(ImVec2(p.x + cell * i, p.y), ImVec2(p.x + cell * (i + 1), p.y + frame));
        const ImGuiID id = ImHashData(&i, sizeof(i), base);
        if (!ImGui::ItemAdd(bb, id))
            continue;

        bool hovered = false, held = false;
        if (ImGui::ButtonBehavior(bb, id, &hovered, &held) && *current != i)
        {
            *current = i;
            changed = true;
        }

        const ImDrawFlags corners = count == 1       ? ImDrawFlags_RoundCornersAll
                                    : i == 0         ? ImDrawFlags_RoundCornersLeft
                                    : i == count - 1 ? ImDrawFlags_RoundCornersRight
                                                     : ImDrawFlags_RoundCornersNone;
        const bool selected = *current == i;
        if (selected || hovered)
            window->DrawList->AddRectFilled(bb.Min, bb.Max, selected ? Accent() : ImGui::GetColorU32(ImGuiCol_ButtonHovered),
                                            rounding, corners);
        if (i > 0 && !selected && *current != i - 1)
            window->DrawList->AddLine(ImVec2(bb.Min.x, bb.Min.y + Px(6)), ImVec2(bb.Min.x, bb.Max.y - Px(6)), LineColor());
        ImGui::RenderNavCursor(bb, id);

        const ImVec2 size = ImGui::CalcTextSize(items[i]);
        window->DrawList->AddText(ImVec2(std::floor((bb.Min.x + bb.Max.x - size.x) * 0.5f),
                                         std::floor((bb.Min.y + bb.Max.y - size.y) * 0.5f)),
                                  selected ? OnAccent() : TextColor(), items[i]);
    }
    window->DrawList->AddRect(p, ImVec2(p.x + cell * count, p.y + frame), ImGui::GetColorU32(ImGuiCol_Border), rounding);
    return changed;
}

void ValueRow(const char* label, const char* value, Tone tone)
{
    Row row;
    if (!BeginRow(label, row))
        return;

    const ImVec2 size = ImGui::CalcTextSize(value);
    LayoutRow(row, row.controlX + size.x);
    ImGui::ItemAdd(ImRect(row.origin, ImVec2(row.controlX + size.x, row.origin.y + row.height)), 0);
    row.window->DrawList->AddText(ImVec2(row.controlX, row.origin.y + std::floor((row.height - size.y) * 0.5f)),
                                  ImGui::GetColorU32(ToneColor(tone)), value);
}

bool ButtonRow(const char* label, const char* button)
{
    Row row;
    if (!BeginRow(label, row))
        return false;
    row.controlWidth = std::min(row.controlWidth, std::max(Px(120), ImGui::CalcTextSize(button, nullptr, true).x + Px(28)));
    if (!row.split)
        return ImGui::Button(button);
    ImGui::PushID(label);
    const bool pressed = InRow(label, row, [&](const char*) { return ImGui::Button(button, ImVec2(row.controlWidth, 0)); });
    ImGui::PopID();
    return pressed;
}

bool CustomRow(const char* label, const std::function<bool(float width)>& draw)
{
    Row row;
    if (!BeginRow(label, row))
        return false;
    if (!row.split)
        return draw(row.controlWidth);
    return InRow(label, row, [&](const char*) { return draw(row.controlWidth); });
}

bool Button(const char* label, ImVec2 size)
{
    // 接在一行设置后面时，和该行的文字对齐。
    const ImGuiWindow* window = ImGui::GetCurrentWindow();
    const bool afterRow = window->DC.IsSameLine && lastRow.window == window->ID &&
                          lastRow.frame == ImGui::GetFrameCount() && lastRow.lineY == window->DC.CursorPosPrevLine.y;
    return ImGui::ButtonEx(label, size, afterRow ? ImGuiButtonFlags_AlignTextBaseLine : ImGuiButtonFlags_None);
}

void SeparatorText(const char* label)
{
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return;

    if (window->DC.IsSameLine)
        ImGui::NewLine();

    // 页面最上面的小标题不再额外留白
    const bool first = window->DC.CursorPos.y <= window->DC.CursorStartPos.y + Px(4);
    if (!first)
        ImGui::Dummy(ImVec2(0.0f, Px(10)));

    PushBold(1.12f);
    ImGui::TextUnformatted(label, ImGui::FindRenderedTextEnd(label));
    PopBold();
}

static bool Header(const char* label, ImGuiTreeNodeFlags flags, ImGuiID* outId)
{
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return false;

    if (window->DC.IsSameLine)
        ImGui::NewLine();

    const ImGuiID id = window->GetID(label);
    *outId = id;
    const char* labelEnd = ImGui::FindRenderedTextEnd(label);

    const float width = std::max(ImGui::GetContentRegionAvail().x, Px(160));
    const float height = std::max(Px(36), ImGui::GetFrameHeight() + Px(6));
    const ImRect bb(window->DC.CursorPos, ImVec2(window->DC.CursorPos.x + width, window->DC.CursorPos.y + height));
    bool open = ImGui::TreeNodeUpdateNextOpen(id, flags);

    ImGui::ItemSize(ImVec2(width, height), std::floor((height - ImGui::GetFontSize()) * 0.5f));
    if (!ImGui::ItemAdd(bb, id))
        return open;

    bool hovered = false, held = false;
    const bool toggle = ImGui::ButtonBehavior(bb, id, &hovered, &held);
    if (toggle)
    {
        open = !open;
        window->DC.StateStorage->SetInt(id, open);
    }

    window->DrawList->AddRectFilled(bb.Min, bb.Max, ImGui::GetColorU32(hovered ? ImGuiCol_HeaderHovered : ImGuiCol_Header),
                                    ImGui::GetStyle().FrameRounding);
    ImGui::RenderNavCursor(bb, id);
    DrawIcon(window->DrawList, open ? Icon::ChevronDown : Icon::ChevronRight,
             ImVec2(bb.Min.x + Px(17), std::floor((bb.Min.y + bb.Max.y) * 0.5f)), Px(9), open ? Accent() : DimColor());
    window->DrawList->AddText(ImVec2(bb.Min.x + Px(34), bb.Min.y + std::floor((height - ImGui::GetFontSize()) * 0.5f)),
                              TextColor(), label, labelEnd);
    return open;
}

bool SectionHeader(const char* label, ImGuiTreeNodeFlags flags)
{
    if (flat)
    {
        SeparatorText(label);
        return true;
    }

    ImGuiID id = 0;
    return Header(label, flags, &id);
}

bool TreeNode(const char* label)
{
    ImGuiID id = 0;
    const bool open = Header(label, 0, &id);
    if (open)
        ImGui::TreePushOverrideID(id);
    return open;
}

void HelpMarker(const char* tip)
{
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return;

    const float size = std::floor(ImGui::GetFontSize() * 0.95f);
    ImVec2 center;
    bool hovered = false;
    const bool forRow = lastRow.window == window->ID && lastRow.frame == ImGui::GetFrameCount() &&
                        lastRow.lineY == window->DC.CursorPosPrevLine.y;

    if (forRow)
    {
        center = ImVec2(lastRow.label.Max.x + Px(6) + size * 0.5f, std::floor(lastRow.label.GetCenter().y + 0.5f));
        const ImRect hit(lastRow.label.Min, ImVec2(center.x + size * 0.5f, lastRow.label.Max.y));
        hovered = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(hit.Min, hit.Max);
    }
    else
    {
        ImGui::SameLine(0.0f, Px(6));
        const ImVec2 p = window->DC.CursorPos;
        const float line = std::max(ImGui::GetFontSize(), window->DC.CurrLineSize.y);
        ImGui::Dummy(ImVec2(size, ImGui::GetFontSize()));
        center = ImVec2(p.x + size * 0.5f, p.y + std::floor(line * 0.5f));
        hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
    }

    // 说明不受禁用状态影响，灰掉的选项更需要看说明
    const ImU32 color = hovered ? Accent() : DimColor(0.75f);
    window->DrawList->AddCircle(center, size * 0.5f, color, 20, std::max(1.0f, uiScale));
    const float fontSize = std::floor(size * 0.78f);
    const ImVec2 mark = ImGui::GetFont()->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, "?");
    window->DrawList->AddText(ImGui::GetFont(), fontSize, ImVec2(center.x - mark.x * 0.5f, center.y - mark.y * 0.5f), color, "?");

    if (hovered && ImGui::BeginTooltip())
    {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34.0f);
        ImGui::TextUnformatted(tip);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

bool ResetButton(const char* id)
{
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return false;

    const float size = ImGui::GetFontSize() + Px(6);
    const ImGuiID itemId = window->GetID(id);
    const float baseline = window->DC.CurrLineTextBaseOffset;
    const ImVec2 p(window->DC.CursorPos.x, window->DC.CursorPos.y + std::max(0.0f, baseline - Px(3)));
    const ImRect bb(p, ImVec2(p.x + size, p.y + size));
    ImGui::ItemSize(ImVec2(size, ImGui::GetFontSize()), 0.0f);
    if (!ImGui::ItemAdd(bb, itemId))
        return false;

    bool hovered = false, held = false;
    const bool pressed = ImGui::ButtonBehavior(bb, itemId, &hovered, &held);
    ImGui::RenderNavCursor(bb, itemId);
    if (hovered)
        window->DrawList->AddRectFilled(bb.Min, bb.Max, ImGui::GetColorU32(ImGuiCol_ButtonHovered), ImGui::GetStyle().FrameRounding);
    DrawIcon(window->DrawList, Icon::Reset, bb.GetCenter(), std::floor(size * 0.52f), hovered ? Accent() : DimColor(0.8f));
    if (hovered)
        ImGui::SetTooltip("%s", MENU_TEXT("Reset to default", u8"恢复默认"));
    return pressed;
}

bool PrimaryButton(const char* label, ImVec2 size)
{
    ImGui::PushStyleColor(ImGuiCol_Button, Accent(0.94f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Accent());
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, Accent(0.8f));
    ImGui::PushStyleColor(ImGuiCol_Text, OnAccent());
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    return pressed;
}

bool GhostButton(const char* label, ImVec2 size)
{
    ImGui::PushStyleColor(ImGuiCol_Button, 0);
    ImGui::PushStyleColor(ImGuiCol_Border, 0);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleColor(3);
    return pressed;
}

bool Swatch(const char* id, const ImVec4& color, bool selected)
{
    const float size = ImGui::GetFrameHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(size, size), ImGuiButtonFlags_EnableNav);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 center(p.x + size * 0.5f, p.y + size * 0.5f);
    draw->AddCircleFilled(center, size * 0.5f - Px(5), ImGui::GetColorU32(ToneMap(color)), 28);
    if (selected || hovered)
        draw->AddCircle(center, size * 0.5f - Px(2), selected ? TextColor() : DimColor(), 28, std::max(1.0f, 1.5f * uiScale));
    return pressed;
}

void NavGroup(const char* label)
{
    ImGui::Dummy(ImVec2(0.0f, Px(12)));
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    ImGui::PushFontSize(std::round(uiFontSize * 0.88f));
    const ImVec2 size = ImGui::CalcTextSize(label);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddText(ImVec2(p.x + Px(20), p.y), DimColor(), label);
    const float y = p.y + std::floor(size.y * 0.55f);
    draw->AddLine(ImVec2(p.x + Px(20) + size.x + Px(12), y), ImVec2(p.x + width - Px(18), y), LineColor());
    ImGui::Dummy(ImVec2(0.0f, size.y + Px(3)));
    ImGui::PopFontSize();
}

bool NavItem(const char* label, bool selected, bool hasTone, Tone tone)
{
    const float width = ImGui::GetContentRegionAvail().x;
    const float height = std::max(Px(34), ImGui::GetFontSize() + Px(16));
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(label, ImVec2(width, height), ImGuiButtonFlags_EnableNav);
    const bool hovered = ImGui::IsItemHovered() || ImGui::IsItemFocused();
    ImDrawList* draw = ImGui::GetWindowDrawList();

    if (selected)
    {
        draw->AddRectFilled(p, ImVec2(p.x + width, p.y + height), Accent(0.16f));
        draw->AddRectFilled(p, ImVec2(p.x + Px(3), p.y + height), Accent());
    }
    else if (hovered)
        draw->AddRectFilled(p, ImVec2(p.x + width, p.y + height), ImGui::GetColorU32(ImGuiCol_HeaderHovered, 0.6f));

    if (selected)
        PushBold();
    const ImU32 color = selected ? ImGui::GetColorU32(ImGuiCol_CheckMark) : TextColor(hovered ? 1.0f : 0.86f);
    draw->AddText(ImVec2(p.x + Px(28), p.y + std::floor((height - ImGui::GetFontSize()) * 0.5f)), color, label,
                  ImGui::FindRenderedTextEnd(label));
    if (selected)
        PopBold();

    if (hasTone)
        draw->AddCircleFilled(ImVec2(p.x + width - Px(24), p.y + std::floor(height * 0.5f)), Px(3), ImGui::GetColorU32(ToneColor(tone)), 16);
    return pressed;
}

void Notice(Tone tone, const char* text)
{
    const float width = ImGui::GetContentRegionAvail().x;
    const float wrap = width - Px(32);
    const ImVec2 size = ImGui::CalcTextSize(text, nullptr, false, wrap);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float height = size.y + Px(18);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImU32 color = ImGui::GetColorU32(ToneColor(tone));
    draw->AddRectFilled(p, ImVec2(p.x + width, p.y + height), ImGui::GetColorU32(ImGuiCol_FrameBg), ImGui::GetStyle().FrameRounding);
    draw->AddRectFilled(p, ImVec2(p.x + Px(3), p.y + height), color, ImGui::GetStyle().FrameRounding, ImDrawFlags_RoundCornersLeft);
    ImGui::RenderTextWrapped(ImVec2(p.x + Px(16), p.y + Px(9)), text, nullptr, wrap);
    ImGui::Dummy(ImVec2(width, height));
}
} // namespace MenuUi
