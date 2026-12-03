#include "ClaudeUsagePlugin.h"

#include "TimeUtil.h"
#include "UsageService.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>

namespace {

// -1 = 尚未确定，0 = 非中文，1 = 中文
volatile LONG g_use_chinese = -1;

const wchar_t* Pick(const wchar_t* zh, const wchar_t* en)
{
    return PluginUseChinese() ? zh : en;
}

/** 当前 provider 模式显示名（BuildTooltip / GetCommandName 都要用） */
const wchar_t* ProviderModeLabel(usage::ProviderMode m, bool zh)
{
    switch (m)
    {
    case usage::ProviderMode::Official: return L"Anthropic Claude";
    case usage::ProviderMode::Minimax:  return L"MiniMax";
    case usage::ProviderMode::Agy:      return L"Google Gemini";
    case usage::ProviderMode::Auto:     return zh ? L"自动模式（按 ANTHROPIC_BASE_URL）" : L"Auto mode (per ANTHROPIC_BASE_URL)";
    }
    return L"";
}

/** 把百分比按 cship 的方式取整成字符串 */
std::wstring FormatPercent(double utilization)
{
    if (utilization < 0.0)
        utilization = 0.0;
    wchar_t buffer[16]{};
    _snwprintf_s(buffer, _TRUNCATE, L"%.0f%%", utilization);
    return buffer;
}

/** 取路径末级目录名（例如 D:\a\b\proj -> proj）；根路径如 D:\ 原样保留 */
std::wstring BasenameOf(const std::wstring& path)
{
    size_t end = path.size();
    while (end > 0 && (path[end - 1] == L'\\' || path[end - 1] == L'/'))
        --end;
    if (end == 0)
        return path;
    const size_t sep = path.find_last_of(L"\\/", end - 1);
    if (sep == std::wstring::npos)
        return path.substr(0, end);
    return path.substr(sep + 1, end - sep - 1);
}

/** 按 UTF-16 代理对安全截断，超出 max_chars 时末尾补 "..." */
void TruncateSafe(std::wstring& text, size_t max_chars)
{
    if (text.size() <= max_chars)
        return;
    if (max_chars <= 3)
    {
        text.resize(max_chars);
        return;
    }
    size_t cut = max_chars - 3;
    if (cut > 0 && text[cut - 1] >= 0xD800 && text[cut - 1] <= 0xDBFF)
        --cut;
    text.resize(cut);
    text += L"...";
}

/** 折叠换行/多余空白为单行并限制长度，防止长报错或长路径撑爆鼠标提示 */
std::wstring SingleLineClip(const std::wstring& text, size_t max_chars)
{
    std::wstring out;
    out.reserve(std::min(text.size(), max_chars + 1));
    bool prev_space = false;
    for (wchar_t ch : text)
    {
        if (ch == L'\r' || ch == L'\n' || ch == L'\t')
            ch = L' ';
        if (ch == L' ')
        {
            if (out.empty() || prev_space)
                continue;
            prev_space = true;
        }
        else
        {
            prev_space = false;
        }
        out.push_back(ch);
    }
    while (!out.empty() && out.back() == L' ')
        out.pop_back();
    TruncateSafe(out, max_chars);
    return out;
}

// TrafficMonitor 主程序（MFC CToolTipCtrl::UpdateTipText）对主程序自带提示与所有插件
// GetTooltipInfo() 拼接后的总长度有 1024 字符硬上限（TrafficMonitor Issue #2413），
// 超过会抛出 CInvalidArgException 并弹出「遇到不适当的参数。」。
// 这里把本插件单次返回的提示严格控制在 380 字符以内，为主程序及其他插件留足余量。
constexpr size_t kMaxTooltipChars = 380;
constexpr size_t kMaxTooltipTerminals = 5;

/** 用纯色填充一块矩形 */
void FillSolid(HDC dc, const RECT& rect, COLORREF color)
{
    if (rect.right <= rect.left || rect.bottom <= rect.top)
        return;
    HBRUSH brush = ::CreateSolidBrush(color);
    if (brush == nullptr)
        return;
    ::FillRect(dc, &rect, brush);
    ::DeleteObject(brush);
}

/** 用纯色画一个无描边的实心圆 */
void FillDot(HDC dc, int center_x, int center_y, int diameter, COLORREF color)
{
    if (diameter <= 0)
        return;
    HBRUSH brush = ::CreateSolidBrush(color);
    if (brush == nullptr)
        return;
    HGDIOBJ old_brush = ::SelectObject(dc, brush);
    HGDIOBJ old_pen = ::SelectObject(dc, ::GetStockObject(NULL_PEN));   // 不描边，纯色块
    const int radius = diameter / 2;
    ::Ellipse(dc, center_x - radius, center_y - radius, center_x + radius, center_y + radius);
    ::SelectObject(dc, old_pen);
    ::SelectObject(dc, old_brush);
    ::DeleteObject(brush);
}

/**
 * 终端状态对应的圆点颜色。正常完成/需要关注/出错复用用量进度条的三档配色
 * （normal/warn/critical），改一处两边跟着变；思考中/空闲没有对应的阈值色，
 * 单独给两个可配置的默认值。
 *
 * 用 GDI 自己画圆点、不用彩色 emoji 字符：GDI 的文字绘制（DrawTextW 等）不认
 * 字体自带的调色板（emoji 用的 COLR/CPAL 彩色字体表），只按 SetTextColor 设的
 * 单一颜色画字形轮廓，彩色 emoji 会被画成黑白轮廓。自己指定 RGB 画图形才能
 * 保证颜色一定对，也是现有进度条（FillSolid）已经验证过在任务栏能正确显示颜色的
 * 同一套机制。
 */
COLORREF StateDotColor(terminals::State state, const usage::DisplayConfig& cfg)
{
    switch (state)
    {
    case terminals::State::Idle:     return cfg.terminal_idle_color;
    case terminals::State::Thinking: return cfg.terminal_thinking_color;
    case terminals::State::Waiting:  return cfg.warn_color;
    case terminals::State::Done:     return cfg.normal_color;
    case terminals::State::Error:    return cfg.critical_color;
    }
    return cfg.terminal_idle_color;
}

/**
 * 圆点直径，按 hDC 的 DPI 缩放（96 DPI 下 10px）。
 *
 * 故意不用显示区域的高度 h 来推：GetItemWidthEx 拿不到 h（接口只给 hDC），
 * 如果 DrawItem 用 h、GetItemWidthEx 用字体行高去估，两边极易算出不同的直径，
 * 于是 GetItemWidthEx 报的宽度和 DrawItem 实际画出来的宽度对不上，
 * 多出来的圆点会被 DrawItem 里的越界保护悄悄裁掉。两处统一只认 hDC 的 DPI，
 * 才能保证宽度估算和实际绘制永远一致。
 */
int DotDiameterFor(HDC dc)
{
    int dpi = ::GetDeviceCaps(dc, LOGPIXELSY);
    if (dpi <= 0)
        dpi = 96;
    const int base_diameter_at_96dpi = 10;
    return std::max(6, ::MulDiv(base_diameter_at_96dpi, dpi, 96));
}

/**
 * 把颜色向背景方向压暗，用作进度条的底槽。
 * 深色背景往黑压，浅色背景往白提，这样底槽在两种主题下都只是"淡一档"。
 */
COLORREF TowardBackground(COLORREF color, bool dark_mode)
{
    const double keep = 0.30;
    auto mix = [&](BYTE channel) -> BYTE
    {
        const double target = dark_mode ? 0.0 : 255.0;
        return static_cast<BYTE>(channel * keep + target * (1.0 - keep));
    };
    return RGB(mix(GetRValue(color)), mix(GetGValue(color)), mix(GetBValue(color)));
}

}   // namespace

bool PluginUseChinese()
{
    LONG cached = ::InterlockedCompareExchange(&g_use_chinese, -1, -1);
    if (cached < 0)
    {
        const LANGID lang = ::GetUserDefaultUILanguage();
        cached = (PRIMARYLANGID(lang) == LANG_CHINESE) ? 1 : 0;
        ::InterlockedExchange(&g_use_chinese, cached);
    }
    return cached != 0;
}

//////////////////////////////////////////////////////////////////////////
// CUsageItem

const wchar_t* CUsageItem::GetItemName() const
{
    switch (m_kind)
    {
    case K_FIVE_HOUR:     return Pick(L"Claude 5小时用量", L"Claude 5h Usage");
    case K_SEVEN_DAY:     return Pick(L"Claude 7天用量", L"Claude 7d Usage");
    case K_AGY_FIVE_HOUR: return Pick(L"Google Gemini 5小时用量", L"Google Gemini 5h Usage");
    case K_AGY_SEVEN_DAY: return Pick(L"Google Gemini 7天用量", L"Google Gemini 7d Usage");
    }
    return L"";
}

const wchar_t* CUsageItem::GetItemId() const
{
    // 唯一 ID，只能包含字母和数字。刻意与其他 Claude 插件区分开，
    // 这样本插件可以和已安装的插件共存。
    switch (m_kind)
    {
    case K_FIVE_HOUR:     return L"ClaudeUsageOAuth5h";
    case K_SEVEN_DAY:     return L"ClaudeUsageOAuth7d";
    case K_AGY_FIVE_HOUR: return L"AgyUsage5h";
    case K_AGY_SEVEN_DAY: return L"AgyUsage7d";
    }
    return L"";
}

const usage::ItemDisplay& CUsageItem::Layout() const
{
    const usage::DisplayConfig& cfg = m_owner.Display();
    switch (m_kind)
    {
    case K_FIVE_HOUR:     return cfg.five_hour;
    case K_SEVEN_DAY:     return cfg.seven_day;
    case K_AGY_FIVE_HOUR: return cfg.agy_five_hour;
    case K_AGY_SEVEN_DAY: return cfg.agy_seven_day;
    }
    return cfg.five_hour;
}

const wchar_t* CUsageItem::GetItemLableText() const
{
    return Layout().label.c_str();
}

const wchar_t* CUsageItem::GetItemValueText() const
{
    return m_value_text.c_str();
}

const wchar_t* CUsageItem::GetItemValueSampleText() const
{
    // 非自绘时标签由主程序单独绘制，这里只给数值部分的宽度基准
    m_sample_text = BuildValueSampleText();
    return m_sample_text.c_str();
}

bool CUsageItem::IsCustomDraw() const
{
    return m_owner.Display().custom_draw;
}

std::wstring CUsageItem::BuildValueSampleText() const
{
    // 三方模型场景下显示的是「三方」两字，要比「100% (23h59m)」短很多——
    // 按真实情况来估值，避免给窗口布局腾太多宽度。独立 agy 显示项不走 Claude 的 ThirdParty。
    if (!IsAgyKind())
    {
        const usage::Snapshot snap = usage::Service::Instance().GetSnapshot();
        if (snap.last_status == usage::Status::ThirdParty)
        {
            const std::wstring& label = Layout().label;
            return label.empty() ? std::wstring(L"三方") : label + L" 三方";
        }
    }
    // 最坏情况：三位数百分比、最长的剩余时间串、最长的绝对时刻串
    return usage::ApplyFormat(Layout().format, 100.0, L"23h59m", L"88-88 88:88");
}

std::wstring CUsageItem::BuildFullSampleText() const
{
    const std::wstring& label = Layout().label;
    const std::wstring value = BuildValueSampleText();
    return label.empty() ? value : label + L" " + value;
}

int CUsageItem::GetItemWidth() const
{
    // 只在 GetItemWidthEx 返回 0 时才会用到，按 96 DPI 给一个够用的估值
    return 100;
}

int CUsageItem::GetItemWidthEx(void* hDC) const
{
    HDC dc = static_cast<HDC>(hDC);
    if (dc == nullptr)
        return 0;   // 返回 0 让主程序退回到 GetItemWidth

    // 主程序自己也用 DrawText(DT_CALCRECT) 测宽度，GetTextExtent 得到的是理论宽度、不够准
    const std::wstring sample = BuildFullSampleText();
    RECT measured{ 0, 0, 0, 0 };
    ::DrawTextW(dc, sample.c_str(), -1, &measured,
                DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);

    // 右侧留一点呼吸空间，避免和相邻显示项贴死。用字高推算，天然跟随 DPI。
    TEXTMETRICW metrics{};
    int padding = 4;
    if (::GetTextMetricsW(dc, &metrics))
        padding = std::max(4, static_cast<int>(metrics.tmHeight / 3));

    return (measured.right - measured.left) + padding;
}

COLORREF CUsageItem::PickBarColor(COLORREF base) const
{
    if (m_percent < 0.0)
        return base;   // 无数据时不做颜色提示
    const usage::DisplayConfig& cfg = m_owner.Display();
    if (!cfg.bar_color_enabled)
        return base;   // 用户关掉了进度条配色，退回 base 色
    if (m_percent >= cfg.critical_threshold)
        return cfg.critical_color;
    if (m_percent >= cfg.warn_threshold)
        return cfg.warn_color;
    return cfg.normal_color;
}

void CUsageItem::DrawItem(void* hDC, int x, int y, int w, int h, bool dark_mode)
{
    HDC dc = static_cast<HDC>(hDC);
    if (dc == nullptr || w <= 0 || h <= 0)
        return;

    const usage::DisplayConfig& cfg = m_owner.Display();
    const COLORREF base = m_owner.GetBaseTextColor(dark_mode);
    // 文字颜色固定用 base，不随阈值变化：白底配红/黄字太糊，看不清具体数值。
    // 阈值配色只体现在下面的进度条上（绿/黄/红）。
    const COLORREF bar_color = PickBarColor(base);

    const int saved_dc = ::SaveDC(dc);

    RECT text_rect{ x, y, x + w, y + h };

    // 底部细条：高度取字高的十分之一左右，太矮的显示区域就不画，优先保证文字可读
    int bar_height = 0;
    if (cfg.show_bar && m_percent >= 0.0)
    {
        const int wanted = std::max(2, h / 12);
        if (h - wanted - 1 >= 9)
        {
            bar_height = wanted;
            text_rect.bottom -= bar_height + 1;
        }
    }

    ::SetBkMode(dc, TRANSPARENT);
    ::SetTextColor(dc, base);
    // 必须用 DrawTextW：主程序会替换插件导入表中 user32 的 DrawText 系列函数，
    // 任务栏的 Direct2D 渲染依赖这个拦截点，改用 TextOut 会画不出来。
    ::DrawTextW(dc, m_full_text.c_str(), -1, &text_rect,
                DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);

    if (bar_height > 0)
    {
        const RECT track{ x, y + h - bar_height, x + w, y + h };
        FillSolid(dc, track, TowardBackground(base, dark_mode));

        const double ratio = std::min(1.0, std::max(0.0, m_percent / 100.0));
        const int filled = static_cast<int>(w * ratio + 0.5);
        if (filled > 0)
        {
            const RECT fill{ x, track.top, x + filled, track.bottom };
            FillSolid(dc, fill, bar_color);
        }
    }

    ::RestoreDC(dc, saved_dc);
}

int CUsageItem::OnMouseEvent(MouseEventType type, int /*x*/, int /*y*/,
                             void* /*hWnd*/, int /*flag*/)
{
    if (type == MT_DBCLICKED)
    {
        if (IsAgyKind())
            m_owner.ForceReloadAgy();
        else
            usage::Service::Instance().RequestRefresh();
        return 1;
    }
    return 0;   // 其余事件交回主程序（右键仍然弹出主程序菜单）
}

int CUsageItem::IsDrawResourceUsageGraph() const
{
    return m_percent >= 0.0 ? 1 : 0;
}

float CUsageItem::GetResourceUsageGraphValue() const
{
    if (m_percent < 0.0)
        return 0.0f;
    return static_cast<float>(std::min(1.0, std::max(0.0, m_percent / 100.0)));
}

const usage::Period* CUsageItem::PickPeriod(const usage::Data& data) const
{
    return m_kind == K_FIVE_HOUR ? &data.five_hour : &data.seven_day;
}

const usage::Period* CUsageItem::PickAgyPeriod(const agy::Snapshot& snapshot) const
{
    return m_kind == K_AGY_FIVE_HOUR ? &snapshot.five_hour : &snapshot.seven_day;
}

void CUsageItem::UpdateFromAgy(const agy::Snapshot& snapshot, time_t now)
{
    const usage::ItemDisplay& layout = Layout();

    if (!snapshot.has_data)
    {
        m_value_text = L"--";
        m_percent = -1.0;
    }
    else
    {
        const usage::Period* period = PickAgyPeriod(snapshot);
        if (!period->present)
        {
            m_value_text = L"N/A";
            m_percent = -1.0;
        }
        else if (period->resets_at > 0 && now >= period->resets_at)
        {
            // 该周期已经过了重置时刻，但快照尚未收到新一轮数据（例如老会话刚唤醒）：
            // 不沿用上一周期的旧百分比，也不伪造 0%（避免与真实已用 0% 混淆），
            // 直接置为未知状态并提示已重置，等新周期数据到达后再恢复百分比与进度条。
            m_percent = -1.0;
            m_value_text = Pick(L"-- (已重置)", L"-- (reset)");
        }
        else if (period->resets_at == 0 && period->utilization <= 0.01)
        {
            // 新周期已重置且尚未产生消耗（agy 返回 remaining_fraction=1, reset_time=1970-01-01）
            m_percent = 0.0;
            m_value_text = usage::ApplyFormat(layout.format, 0.0, L"--", L"--");
        }
        else
        {
            m_percent = period->utilization;
            m_value_text = usage::ApplyFormat(
                layout.format, period->utilization,
                timeutil::FormatTimeToReset(period->resets_at, now),
                timeutil::FormatResetAt(period->resets_at, now));
        }
    }

    m_full_text = layout.label.empty() ? m_value_text : layout.label + L" " + m_value_text;
}

void CUsageItem::Update(const usage::Snapshot& snapshot, time_t now)
{
    const usage::ItemDisplay& layout = Layout();

    // 三方模型不走 OAuth 用量接口：直接用「三方」当主显示，避免刷出"--"或
    // 反复试错 401 让界面一直闪。鼠标提示里再讲清楚原因。
    if (snapshot.last_status == usage::Status::ThirdParty)
    {
        m_value_text = L"三方";   // 「三方」
        m_percent = -1.0;
        m_full_text = layout.label.empty() ? m_value_text : layout.label + L" " + m_value_text;
        return;
    }

    if (!snapshot.has_data)
    {
        m_value_text = L"--";
        m_percent = -1.0;
    }
    else
    {
        const usage::Period* period = PickPeriod(snapshot.data);
        if (!period->present)
        {
            // Enterprise 等账号类型可能不返回标准窗口
            m_value_text = L"N/A";
            m_percent = -1.0;
        }
        else if (period->resets_at > 0 && now >= period->resets_at)
        {
            // 该周期已经过了重置时刻，但快照尚未收到新一轮数据（例如老会话刚唤醒）：
            // 不沿用上一周期的旧百分比，也不伪造 0%（避免与真实已用 0% 混淆），
            // 直接置为未知状态并提示已重置，等新周期数据到达后再恢复百分比与进度条。
            m_percent = -1.0;
            m_value_text = Pick(L"-- (已重置)", L"-- (reset)");
        }
        else if (period->resets_at == 0 && period->utilization <= 0.01)
        {
            // 新周期已重置且尚未产生消耗（agy 返回 remaining_fraction=1, reset_time=1970-01-01）
            m_percent = 0.0;
            m_value_text = usage::ApplyFormat(layout.format, 0.0, L"--", L"--");
        }
        else
        {
            m_percent = period->utilization;
            m_value_text = usage::ApplyFormat(
                layout.format, period->utilization,
                timeutil::FormatTimeToReset(period->resets_at, now),
                timeutil::FormatResetAt(period->resets_at, now));
        }
    }

    m_full_text = layout.label.empty() ? m_value_text : layout.label + L" " + m_value_text;
}

//////////////////////////////////////////////////////////////////////////
// CTerminalStatusItem

const wchar_t* CTerminalStatusItem::GetItemName() const
{
    return Pick(L"AI 终端状态 (Claude/Gemini)", L"AI Terminal Status (Claude/Gemini)");
}

const wchar_t* CTerminalStatusItem::GetItemId() const
{
    return L"ClaudeTerminalStatus";
}

const wchar_t* CTerminalStatusItem::GetItemLableText() const
{
    return L"";   // 只用图标说话，不需要文字标签
}

const wchar_t* CTerminalStatusItem::GetItemValueText() const
{
    return m_icon_text.c_str();
}

const wchar_t* CTerminalStatusItem::GetItemValueSampleText() const
{
    return m_icon_text.empty() ? terminals::StateEmoji(terminals::State::Idle) : m_icon_text.c_str();
}

bool CTerminalStatusItem::IsCustomDraw() const
{
    return m_owner.Display().custom_draw;
}

int CTerminalStatusItem::GetItemWidth() const
{
    return 24;   // 只在 GetItemWidthEx 返回 0 时才会用到：一个图标的估值
}

int CTerminalStatusItem::GetItemWidthEx(void* hDC) const
{
    HDC dc = static_cast<HDC>(hDC);
    if (dc == nullptr)
        return 0;

    TEXTMETRICW metrics{};
    const bool have_metrics = ::GetTextMetricsW(dc, &metrics) != FALSE;
    const int padding = have_metrics ? std::max(4, static_cast<int>(metrics.tmHeight / 3)) : 4;

    if (m_entries.empty())
    {
        // 没有终端在跑：宽度按占位文字（"终端无AI应用" / "No AI running"）算
        RECT measured{ 0, 0, 0, 0 };
        ::DrawTextW(dc, m_icon_text.c_str(), -1, &measured,
                    DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
        return (measured.right - measured.left) + padding;
    }

    // 有终端在跑：宽度按圆点个数 + 溢出提示 "+N" 的文字宽度算
    const int diameter = DotDiameterFor(dc);
    const int gap = std::max(2, diameter / 3);

    const usage::DisplayConfig& cfg = m_owner.Display();
    const size_t shown = std::min(m_entries.size(), static_cast<size_t>(cfg.terminal_max_icons));
    int width = static_cast<int>(shown) * (diameter + gap);

    if (m_entries.size() > shown)
    {
        const std::wstring overflow = L"+" + std::to_wstring(m_entries.size() - shown);
        RECT measured{ 0, 0, 0, 0 };
        ::DrawTextW(dc, overflow.c_str(), -1, &measured,
                    DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
        width += (measured.right - measured.left);
    }

    return width + padding;
}

void CTerminalStatusItem::DrawItem(void* hDC, int x, int y, int w, int h, bool dark_mode)
{
    HDC dc = static_cast<HDC>(hDC);
    if (dc == nullptr || w <= 0 || h <= 0)
        return;

    const COLORREF base = m_owner.GetBaseTextColor(dark_mode);
    const int saved_dc = ::SaveDC(dc);
    ::SetBkMode(dc, TRANSPARENT);

    if (m_entries.empty())
    {
        // 没有终端在跑：画占位文字，不需要颜色
        RECT text_rect{ x, y, x + w, y + h };
        ::SetTextColor(dc, base);
        ::DrawTextW(dc, m_icon_text.c_str(), -1, &text_rect,
                    DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
        ::RestoreDC(dc, saved_dc);
        return;
    }

    // 每个终端画一个实心圆点，颜色代表状态——理由见 StateDotColor 上面的注释
    const usage::DisplayConfig& cfg = m_owner.Display();
    const int diameter = DotDiameterFor(dc);
    const int gap = std::max(2, diameter / 3);
    const int center_y = y + h / 2;
    int cursor_x = x + diameter / 2;

    const size_t shown = std::min(m_entries.size(), static_cast<size_t>(cfg.terminal_max_icons));
    size_t drawn = 0;
    for (; drawn < shown && cursor_x + diameter / 2 <= x + w; ++drawn)
    {
        FillDot(dc, cursor_x, center_y, diameter, StateDotColor(m_entries[drawn].state, cfg));
        cursor_x += diameter + gap;
    }

    if (m_entries.size() > drawn)
    {
        const std::wstring overflow = L"+" + std::to_wstring(m_entries.size() - drawn);
        RECT text_rect{ cursor_x - diameter / 2, y, x + w, y + h };
        ::SetTextColor(dc, base);
        ::DrawTextW(dc, overflow.c_str(), -1, &text_rect,
                    DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
    }

    ::RestoreDC(dc, saved_dc);
}

int CTerminalStatusItem::OnMouseEvent(MouseEventType type, int /*x*/, int /*y*/,
                                      void* /*hWnd*/, int /*flag*/)
{
    if (type == MT_DBCLICKED)
    {
        // 状态由 hooks 写文件、插件被动扫描，没有"刷新"的概念，
        // 双击也交回主程序处理（比如弹出显示设置）。
        return 0;
    }
    return 0;
}

void CTerminalStatusItem::Update(time_t now)
{
    // DataRequired 每秒都会被调用一次，跟随它节流到 1 秒扫一次。
    const int kScanIntervalSeconds = 1;
    if (now - m_last_scan_at < kScanIntervalSeconds)
        return;
    m_last_scan_at = now;

    const usage::DisplayConfig& cfg = m_owner.Display();
    m_entries = terminals::Scan(now, cfg.terminal_stale_minutes * 60);

    if (m_entries.empty())
    {
        m_icon_text = PluginUseChinese() ? L"终端无AI应用" : L"No AI running";
        return;
    }

    std::wstring icons;
    const size_t shown = std::min(m_entries.size(), static_cast<size_t>(cfg.terminal_max_icons));
    for (size_t i = 0; i < shown; ++i)
        icons += terminals::StateEmoji(m_entries[i].state);
    if (m_entries.size() > shown)
        icons += L"+" + std::to_wstring(m_entries.size() - shown);

    m_icon_text.swap(icons);
}

std::wstring CTerminalStatusItem::BuildTooltipSection(bool zh) const
{
    std::wstring text = zh ? L"AI 终端：\n" : L"AI terminals:\n";

    if (m_entries.empty())
    {
        text += zh ? L"  终端无AI应用\n" : L"  No AI running\n";
        return text;
    }

    const size_t shown = std::min(m_entries.size(), kMaxTooltipTerminals);
    for (size_t i = 0; i < shown; ++i)
    {
        const terminals::Entry& entry = m_entries[i];
        text += L"  ";
        text += terminals::StateEmoji(entry.state);
        text += L" ";
        if (entry.source == L"agy")
            text += L"[agy] ";
        text += terminals::StateLabel(entry.state, zh);

        if (!entry.cwd.empty())
        {
            text += L" · ";
            text += SingleLineClip(BasenameOf(entry.cwd), 24);
        }
        else
        {
            text += L" · ";
            text += entry.session_id.substr(0, 8);
        }
        if (!entry.model.empty())
        {
            text += L" (";
            text += SingleLineClip(entry.model, 28);
            text += L")";
        }
        if (!entry.error_type.empty())
        {
            text += L" [";
            text += SingleLineClip(entry.error_type, 20);
            text += L"]";
        }
        text += L"\n";
    }
    if (m_entries.size() > shown)
    {
        const size_t hidden = m_entries.size() - shown;
        text += zh ? (L"  ...另有 " + std::to_wstring(hidden) + L" 个终端\n")
                   : (L"  ..." + std::to_wstring(hidden) + L" more\n");
    }
    return text;
}

//////////////////////////////////////////////////////////////////////////
// CClaudeUsagePlugin

CClaudeUsagePlugin& CClaudeUsagePlugin::Instance()
{
    static CClaudeUsagePlugin instance;
    return instance;
}

COLORREF CClaudeUsagePlugin::GetBaseTextColor(bool dark_mode) const
{
    if (m_has_value_text_color)
        return m_value_text_color;
    return dark_mode ? RGB(255, 255, 255) : RGB(0, 0, 0);
}

IPluginItem* CClaudeUsagePlugin::GetItem(int index)
{
    switch (index)
    {
    case 0:
        return &m_item_terminals;
    case 1:
        return &m_item_five_hour;
    case 2:
        return &m_item_seven_day;
    case 3:
        return &m_item_agy_five_hour;
    case 4:
        return &m_item_agy_seven_day;
    default:
        return nullptr;
    }
}

void CClaudeUsagePlugin::RefreshAgySnapshot()
{
    const usage::ProviderConfig pcfg = usage::Service::Instance().GetProviderConfig();
    agy::Config acfg;
    acfg.snapshot_path = pcfg.agy_snapshot_path;
    acfg.five_hour_bucket = pcfg.agy_five_hour_bucket;
    acfg.seven_day_bucket = pcfg.agy_seven_day_bucket;

    unsigned long long stamp = 0;
    const bool exists = agy::TryGetSnapshotFileStamp(acfg, stamp);
    const bool changed = !m_agy_loaded || m_agy_force_reload ||
                         (exists != m_agy_snapshot.file_found) ||
                         (exists && stamp != m_agy_file_stamp);
    if (!changed)
        return;

    m_agy_force_reload = false;
    m_agy_loaded = true;
    m_agy_file_stamp = stamp;
    m_agy_snapshot = agy::LoadSnapshot(acfg);
}

void CClaudeUsagePlugin::DataRequired()
{
    // 主程序的界面线程会频繁调用这里，绝不能做网络请求，
    // 只从后台线程维护的快照里取数并重新格式化倒计时。
    usage::Service::Instance().Start();

    const usage::Snapshot snapshot = usage::Service::Instance().GetSnapshot();
    const time_t now = ::time(nullptr);

    // 终端状态文件和 agy 额度快照都是本地磁盘上的小文件（微秒级），
    // 直接按文件签名变化刷新，无需额外网络线程。
    RefreshAgySnapshot();
    m_item_terminals.Update(now);
    m_item_five_hour.Update(snapshot, now);
    m_item_seven_day.Update(snapshot, now);
    m_item_agy_five_hour.UpdateFromAgy(m_agy_snapshot, now);
    m_item_agy_seven_day.UpdateFromAgy(m_agy_snapshot, now);
    BuildTooltip(snapshot, now);
}

void CClaudeUsagePlugin::BuildTooltip(const usage::Snapshot& snapshot, time_t now)
{
    const bool zh = PluginUseChinese();
    std::wstring text = m_item_terminals.BuildTooltipSection(zh);

    // 顶部一行：当前 provider 模式，方便确认走的是官方、三方还是 agy
    const usage::ProviderMode mode = usage::Service::Instance().GetProviderConfig().mode;
    text += zh ? L"模式：" : L"Mode: ";
    text += (mode == usage::ProviderMode::Auto)
                ? (zh ? L"自动" : L"Auto")
                : ProviderModeLabel(mode, zh);
    text += L"\n";

    auto append_period = [&](const wchar_t* label, const usage::Period& period)
    {
        if (!period.present)
            return;
        text += label;
        if (period.resets_at > 0 && now >= period.resets_at)
        {
            text += zh ? L"已重置(" : L"reset(";
            text += FormatPercent(period.utilization);
            text += L")";
        }
        else
        {
            text += FormatPercent(period.utilization);
            if (period.resets_at != 0)
            {
                text += L" (";
                text += timeutil::FormatTimeToReset(period.resets_at, now);
                text += L")";
            }
        }
        text += L"\n";
    };

    auto append_agy_section = [&](bool standalone_header)
    {
        if (standalone_header)
            text += L"Google Gemini";

        if (!m_agy_snapshot.has_data)
        {
            if (standalone_header)
                text += L": ";
            text += m_agy_snapshot.error.empty()
                        ? (zh ? L"暂无快照\n" : L"No snapshot\n")
                        : SingleLineClip(m_agy_snapshot.error, 60) + L"\n";
            return;
        }

        if (standalone_header)
        {
            if (!m_agy_snapshot.plan_tier.empty())
            {
                text += L" (";
                text += SingleLineClip(m_agy_snapshot.plan_tier, 24);
                text += L")";
            }
            text += L":\n";
        }
        else if (!m_agy_snapshot.plan_tier.empty())
        {
            text += zh ? L"订阅：" : L"Plan: ";
            text += SingleLineClip(m_agy_snapshot.plan_tier, 24);
            text += L"\n";
        }

        for (const agy::Bucket& b : m_agy_snapshot.buckets)
        {
            text += L"  ";
            text += b.id;
            text += L": ";
            if (b.has_fraction)
            {
                if (b.resets_at > 0 && now >= b.resets_at)
                {
                    text += zh ? L"已重置(" : L"reset(";
                    text += FormatPercent(b.utilization);
                    text += L")";
                }
                else
                {
                    text += FormatPercent(b.utilization);
                    if (b.resets_at != 0)
                    {
                        text += L" (";
                        text += timeutil::FormatTimeToReset(b.resets_at, now);
                        text += L")";
                    }
                }
            }
            if (b.has_amount)
            {
                if (b.has_fraction)
                    text += L" · ";
                wchar_t amt[64]{};
                _snwprintf_s(amt, _TRUNCATE, zh ? L"余 %.0f" : L"%.0f left", b.remaining_amount);
                text += amt;
            }
            if (b.disabled)
                text += zh ? L"(禁用)" : L"(off)";
            text += L"\n";
        }

        if (m_agy_snapshot.has_cost && m_agy_snapshot.cost_usd > 0.0)
        {
            wchar_t cost_buf[64]{};
            _snwprintf_s(cost_buf, _TRUNCATE, zh ? L"估算费用：$%.4f\n" : L"Est. cost: $%.4f\n",
                         m_agy_snapshot.cost_usd);
            text += cost_buf;
        }

        text += zh ? L"快照：" : L"Snap: ";
        text += timeutil::FormatClock(m_agy_snapshot.updated_at);
        text += L"\n";
    };

    if (mode == usage::ProviderMode::Agy)
    {
        append_agy_section(false);
    }
    else
    {
        if (snapshot.last_status == usage::Status::ThirdParty)
        {
            text += zh ? L"三方模型：" : L"3P endpoint: ";
            text += snapshot.base_url.empty() ? (zh ? L"(未设置)" : L"(unset)")
                                              : SingleLineClip(snapshot.base_url, 48);
            text += L"\n";
        }
        else if (snapshot.has_data)
        {
            append_period(L"5h: ", snapshot.data.five_hour);
            append_period(L"7d: ", snapshot.data.seven_day);
            append_period(L"Opus 7d: ", snapshot.data.seven_day_opus);
            append_period(L"Sonnet 7d: ", snapshot.data.seven_day_sonnet);

            if (snapshot.data.extra.present && snapshot.data.extra.enabled)
            {
                wchar_t buffer[128]{};
                _snwprintf_s(buffer, _TRUNCATE, L"%s%.0f%% ($%.0f/$%.0f)\n",
                             zh ? L"额外：" : L"Extra: ",
                             snapshot.data.extra.utilization,
                             snapshot.data.extra.used_credits,
                             snapshot.data.extra.monthly_limit);
                text += buffer;
            }

            text += zh ? L"更新：" : L"Upd: ";
            text += timeutil::FormatClock(snapshot.updated_at);
            text += L"\n";
        }
        else
        {
            text += zh ? L"Claude：暂无数据\n" : L"Claude: no data\n";
        }

        if (!snapshot.last_error.empty())
        {
            text += zh ? L"错误：" : L"Err: ";
            text += SingleLineClip(snapshot.last_error, 60);
            text += L"\n";
        }

        // 只要本地存在 agy 快照文件或处于 agy 演示模式，也在提示里附上 agy 分节，
        // 方便同时在任务栏挂着 Claude 和 agy 两个独立显示项的用户一眼看完。
        if (m_agy_snapshot.file_found || m_agy_snapshot.has_data)
            append_agy_section(true);
    }

    while (!text.empty() && text.back() == L'\n')
        text.pop_back();

    TruncateSafe(text, kMaxTooltipChars);
    m_tooltip.swap(text);
}

const wchar_t* CClaudeUsagePlugin::GetInfo(PluginInfoIndex index)
{
    switch (index)
    {
    case TMI_NAME:
        return Pick(L"AI 用量监控", L"AI Usage Monitor");
    case TMI_DESCRIPTION:
        return Pick(L"显示 Anthropic Claude / MiniMax / Google Gemini 的 5 小时与 7 天已用额度、重置倒计时，"
                    L"以及运行中 AI 终端的状态圆点。",
                    L"Shows 5-hour / 7-day usage and reset timers for Anthropic Claude, MiniMax, and "
                    L"Google Gemini, plus live status dots for running AI terminals.");
    case TMI_AUTHOR:
        return L"littleji";
    case TMI_COPYRIGHT:
        return L"MIT License";
    case TMI_VERSION:
        return L"0.1.0";
    case TMI_URL:
        // 本项目的仓库地址。cship 只是取数方式的参考，它的地址写在 UsageApi.h 的注释里
        return L"https://github.com/littleji/claude-usage-monitor";
    default:
        return L"";
    }
}

const wchar_t* CClaudeUsagePlugin::GetTooltipInfo()
{
    return m_tooltip.c_str();
}

void CClaudeUsagePlugin::OnExtenedInfo(ExtendedInfoIndex index, const wchar_t* data)
{
    if (data == nullptr)
        return;

    switch (index)
    {
    case EI_CONFIG_DIR:
        usage::Service::Instance().LoadConfig(std::wstring(data));
        m_display.Load(std::wstring(data));
        break;

    case EI_VALUE_TEXT_COLOR:
        // 主程序传的是 std::to_wstring(COLORREF)，即十进制的 0x00BBGGRR
        m_value_text_color = static_cast<COLORREF>(::wcstoul(data, nullptr, 10));
        m_has_value_text_color = true;
        break;

    default:
        break;
    }
}

void CClaudeUsagePlugin::OnInitialize(ITrafficMonitor* pApp)
{
    m_app = pApp;
    if (pApp != nullptr && pApp->GetAPIVersion() >= 1)
    {
        const LANGID lang = static_cast<LANGID>(pApp->GetLanguageId());
        if (lang != 0)
            ::InterlockedExchange(&g_use_chinese, PRIMARYLANGID(lang) == LANG_CHINESE ? 1 : 0);
    }
    usage::Service::Instance().Start();
}

int CClaudeUsagePlugin::GetCommandCount()
{
    return 5;
}

const wchar_t* CClaudeUsagePlugin::GetCommandName(int command_index)
{
    switch (command_index)
    {
    case 0: return Pick(L"立即刷新用量", L"Refresh usage now");
    case 1: return Pick(L"切换到 Anthropic Claude", L"Switch to Anthropic Claude");
    case 2: return Pick(L"切换到 MiniMax", L"Switch to MiniMax");
    case 3: return Pick(L"切换到 Google Gemini", L"Switch to Google Gemini");
    case 4: return Pick(L"切换到自动模式", L"Switch to Auto mode");
    }
    return nullptr;
}

int CClaudeUsagePlugin::IsCommandChecked(int command_index)
{
    const usage::ProviderMode cur = usage::Service::Instance().GetProviderConfig().mode;
    switch (command_index)
    {
    case 1: return cur == usage::ProviderMode::Official ? 1 : 0;
    case 2: return cur == usage::ProviderMode::Minimax ? 1 : 0;
    case 3: return cur == usage::ProviderMode::Agy ? 1 : 0;
    case 4: return cur == usage::ProviderMode::Auto ? 1 : 0;
    default: return 0;
    }
}

/** 把 [provider] mode 改成指定值；修改后重新读取配置并触发一次刷新 */
void CClaudeUsagePlugin::SwitchProviderMode(const wchar_t* mode_value)
{
    const std::wstring ini_path = usage::Service::Instance().GetConfigPath();
    if (ini_path.empty())
        return;
    ::WritePrivateProfileStringW(L"provider", L"mode", mode_value, ini_path.c_str());
    usage::Service::Instance().ReloadConfig();
    ForceReloadAgy();
    usage::Service::Instance().RequestRefresh();
}

void CClaudeUsagePlugin::OnPluginCommand(int command_index, void* /*hWnd*/, void* /*para*/)
{
    switch (command_index)
    {
    case 0:
        ForceReloadAgy();
        usage::Service::Instance().RequestRefresh();
        break;
    case 1:
        SwitchProviderMode(L"official");
        break;
    case 2:
        SwitchProviderMode(L"minimax");
        break;
    case 3:
        SwitchProviderMode(L"agy");
        break;
    case 4:
        SwitchProviderMode(L"auto");
        break;
    }
}

//////////////////////////////////////////////////////////////////////////

ITMPlugin* TMPluginGetInstance()
{
    return &CClaudeUsagePlugin::Instance();
}
