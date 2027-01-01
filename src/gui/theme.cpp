#include "gui/theme.h"
#include "base/unique_handle.h"

#include <windows.h>
#include <shlobj.h>
#include <filesystem>
#include <vector>

namespace kprof::gui
{
namespace
{
constexpr ImU32 rgb(uint32_t hex) { return IM_COL32((hex >> 16) & 0xFF, (hex >> 8) & 0xFF, hex & 0xFF, 0xFF); }

// running, ready, gpu and interrupt can all be told apart with deuteranopia, protanopia and
// tritanopia, and have a contrast above 3:1 on surface.
constexpr Palette kPalette{
    .running = rgb(0x3A86F0),
    .ready = rgb(0xC98F0E),
    .waiting = rgb(0x5B616D),
    .interrupt = rgb(0xCF3A4E),
    .gpu = rgb(0x12B3A0),
    // The causes of slow frames use these and the ones above, except waiting. Every pair can also be told
    // apart with color blindness.
    .disk = rgb(0xC74DBC),
    .pause = rgb(0xBAA3EC),
    .unexplained = rgb(0xD5D9E0),
    // Every pair, also with interrupt, can be told apart with deuteranopia and protanopia.
    .process = { rgb(0x3A86F0), rgb(0x77B358), rgb(0xE0C9A6) },
    .otherProcess = rgb(0x7C8494),
    // One is dark and the other light, because not everyone can tell them apart by hue.
    .costsMore = rgb(0xD13A24),
    .costsLess = rgb(0x52D6A0),
    .good = rgb(0x3FAE6A),
    .warning = rgb(0xE8B13A),
    .critical = rgb(0xF0716F),
    .text = rgb(0xE6E8EC),
    .muted = rgb(0xA3A9B4),
    // Each background is lighter than the one it sits on. The colors above keep their contrast on all of them.
    .chrome = rgb(0x0D0F12),
    .surface = rgb(0x15171B),
    .panel = rgb(0x1A1D22),
    .raised = rgb(0x1E2127),
    .field = rgb(0x262A32),
    .fieldOver = rgb(0x323743),
    .fieldPressed = rgb(0x3D4452),
    .grid = rgb(0x2C3038),
    .accent = rgb(0x6EA8F7),
    .heat = rgb(0xE8743B),
};

// In the order of CodeColor. Each has a contrast above 4.5:1 on surface, also on a chosen or a hot row.
constexpr ImU32 kCodeColors[] = {
    rgb(0xDDE1E8),      // plain
    rgb(0xCDA0F5),      // keyword
    rgb(0x5FD0BC),      // type
    rgb(0xE8D88F),      // function
    rgb(0xEFA47F),      // string
    rgb(0xB8D99A),      // number
    rgb(0x8FAF8B),      // comment
    rgb(0xC3A6B8),      // directive
    rgb(0xA3A9B4),      // symbol
    rgb(0x9CCBFF),      // register
    rgb(0xF0B455),      // jump
    rgb(0x5FD0BC),      // call
};
static_assert(std::size(kCodeColors) == (size_t)CodeColor::Count);

// A font file mapped in memory. Only the pages in use take up memory, so the fallbacks for other
// scripts, which are tens of MB, cost almost nothing.
class MappedFont
{
public:
    explicit MappedFont(const std::filesystem::path& path)
    {
        UniqueHandle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
        LARGE_INTEGER size{};
        if (!file || !GetFileSizeEx(file.get(), &size) || size.QuadPart > INT_MAX) return;
        UniqueHandle mapping(CreateFileMappingW(file.get(), nullptr, PAGE_READONLY, 0, 0, nullptr));
        if (!mapping) return;
        data_ = MapViewOfFile(mapping.get(), FILE_MAP_READ, 0, 0, 0);
        size_ = (int)size.QuadPart;
    }
    ~MappedFont() { if (data_) UnmapViewOfFile(data_); }
    MappedFont(MappedFont&& other) noexcept : data_(std::exchange(other.data_, nullptr)), size_(other.size_) {}
    void* data() const { return data_; }
    int size() const { return size_; }
private:
    void* data_ = nullptr;
    int size_ = 0;
};

std::vector<MappedFont> g_files;    // they must outlive the atlas
Fonts g_fonts;
float g_scale = 1;

std::filesystem::path fontFolder()
{
    PWSTR text = nullptr;
    std::filesystem::path folder = L"C:\\Windows\\Fonts";
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Fonts, 0, nullptr, &text))) folder = text;
    CoTaskMemFree(text);
    return folder;
}

ImFont* add(const std::filesystem::path& path, bool merge)
{
    MappedFont file(path);
    if (!file.data()) return nullptr;
    ImFontConfig config;
    config.FontDataOwnedByAtlas = false;
    config.MergeMode = merge;
    // These fonts have more space above the capitals than below, and a text would sit low in its button.
    // The offset is relative to SizePixels, so it grows with the scale.
    config.GlyphOffset.y = -1;
    ImFont* font = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(file.data(), file.size(), kBodySize, &config);
    if (font) g_files.push_back(std::move(file));
    return font;
}

ImFont* addFirst(const std::filesystem::path& folder, std::initializer_list<const wchar_t*> names)
{
    for (const wchar_t* name : names)
        if (ImFont* font = add(folder / name, false)) return font;
    return nullptr;
}

ImVec4 vec(ImU32 color) { return ImGui::ColorConvertU32ToFloat4(color); }
}

const Palette& palette() { return kPalette; }
const Fonts& fonts() { return g_fonts; }
float px(float value) { return value * g_scale; }

ImU32 codeColor(CodeColor color) { return kCodeColors[(size_t)color]; }
ImU32 withAlpha(ImU32 color, float alpha)
{
    return (color & ~IM_COL32_A_MASK) | (ImU32)(alpha * 255 + 0.5f) << IM_COL32_A_SHIFT;
}

void loadFonts()
{
    const std::filesystem::path folder = fontFolder();
    // Process and thread names can be in any script.
    auto addFallbacks = [&] {
        for (const wchar_t* name : { L"seguisym.ttf", L"msyh.ttc", L"malgun.ttf", L"YuGothR.ttc" }) add(folder / name, true);
    };
    g_fonts.body = addFirst(folder, { L"segoeui.ttf", L"SegUIVar.ttf", L"tahoma.ttf", L"arial.ttf" });
    if (!g_fonts.body) g_fonts.body = ImGui::GetIO().Fonts->AddFontDefault();
    addFallbacks();
    g_fonts.strong = addFirst(folder, { L"seguisb.ttf", L"segoeuib.ttf", L"tahomabd.ttf", L"arialbd.ttf" });
    if (g_fonts.strong) addFallbacks();
    else g_fonts.strong = g_fonts.body;
    g_fonts.code = addFirst(folder, { L"consola.ttf", L"CascadiaMono.ttf", L"cour.ttf" });
    if (g_fonts.code) addFallbacks();
    else g_fonts.code = g_fonts.body;
    ImGui::GetIO().FontDefault = g_fonts.body;
}

void applyTheme(float scale)
{
    g_scale = scale;
    ImGuiStyle style;
    style.FontSizeBase = kBodySize;
    style.WindowPadding = { 16, 12 };
    style.FramePadding = { 10, 5 };
    style.FrameBorderSize = 0;
    style.ItemSpacing = { 8, 6 };
    style.ItemInnerSpacing = { 6, 4 };
    style.CellPadding = { 8, 4 };
    style.ScrollbarSize = 12;
    style.WindowRounding = 0;
    style.PopupRounding = kPanelRounding;
    style.ChildRounding = kPanelRounding;
    style.FrameRounding = kFieldRounding;
    style.GrabRounding = kFieldRounding;
    style.ScrollbarRounding = 6;
    style.TabRounding = kFieldRounding;
    style.WindowBorderSize = 1;
    style.TabBarOverlineSize = 0;               // App draws its own line over the selected tab
    style.TabBarBorderSize = 0;
    style.DockingSeparatorSize = 4;
    style.DockingNodeHasCloseButton = false;    // App draws its own cross, and the middle button also closes a tab
    style.WindowMenuButtonPosition = ImGuiDir_None;
    style.WindowTitleAlign = { 0, 0.5f };
    style.SeparatorTextBorderSize = 1;
    // Tooltips appear after a short delay even if the mouse keeps moving.
    style.HoverFlagsForTooltipMouse = ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled;
    style.HoverFlagsForTooltipNav = style.HoverFlagsForTooltipMouse;

    const Palette& p = kPalette;
    ImVec4* c = style.Colors;
    ImGui::StyleColorsDark(&style);
    auto set = [&](ImU32 color, std::initializer_list<ImGuiCol> slots) { for (ImGuiCol slot : slots) c[slot] = vec(color); };
    set(p.text, { ImGuiCol_Text, ImGuiCol_InputTextCursor });
    set(p.muted, { ImGuiCol_TextDisabled });
    // The chrome is darker than the views, and the selected tab has the color of its view.
    set(p.surface, { ImGuiCol_WindowBg, ImGuiCol_TabSelected, ImGuiCol_TabDimmedSelected, ImGuiCol_TableHeaderBg });
    set(p.chrome, { ImGuiCol_DockingEmptyBg, ImGuiCol_MenuBarBg, ImGuiCol_TitleBg, ImGuiCol_TitleBgActive, ImGuiCol_TitleBgCollapsed, ImGuiCol_Tab, ImGuiCol_TabDimmed });
    set(p.panel, { ImGuiCol_TabHovered });
    set(p.raised, { ImGuiCol_PopupBg });
    set(p.grid, { ImGuiCol_Border, ImGuiCol_Separator, ImGuiCol_TableBorderStrong, ImGuiCol_TreeLines });
    set(withAlpha(p.grid, 0.6f), { ImGuiCol_TableBorderLight });       // faint, because a table has many rows
    set(p.field, { ImGuiCol_FrameBg, ImGuiCol_Button, ImGuiCol_Header });
    set(p.fieldOver, { ImGuiCol_FrameBgHovered, ImGuiCol_ButtonHovered, ImGuiCol_HeaderHovered, ImGuiCol_ScrollbarGrab });
    set(p.fieldPressed, { ImGuiCol_FrameBgActive, ImGuiCol_ButtonActive, ImGuiCol_HeaderActive, ImGuiCol_ScrollbarGrabHovered, ImGuiCol_ScrollbarGrabActive });
    set(p.accent, { ImGuiCol_TabSelectedOverline, ImGuiCol_NavCursor, ImGuiCol_CheckMark, ImGuiCol_TextLink, ImGuiCol_SeparatorHovered,
                      ImGuiCol_SeparatorActive, ImGuiCol_PlotHistogram, ImGuiCol_DragDropTarget, ImGuiCol_SliderGrab, ImGuiCol_SliderGrabActive,
                      ImGuiCol_ResizeGripHovered, ImGuiCol_ResizeGripActive });
    set(p.waiting, { ImGuiCol_TabDimmedSelectedOverline });
    set(withAlpha(p.accent, 0.35f), { ImGuiCol_TextSelectedBg, ImGuiCol_DockingPreview });
    set(0, { ImGuiCol_ScrollbarBg, ImGuiCol_TableRowBg, ImGuiCol_ResizeGrip });
    set(IM_COL32(255, 255, 255, 6), { ImGuiCol_TableRowBgAlt });
    set(IM_COL32(0, 0, 0, 140), { ImGuiCol_ModalWindowDimBg });

    style.ScaleAllSizes(scale);
    style.FontScaleDpi = scale;
    ImGui::GetStyle() = style;
}
}
