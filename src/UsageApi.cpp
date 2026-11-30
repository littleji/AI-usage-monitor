#include "UsageApi.h"

#include "AgyUsage.h"
#include "Json.h"
#include "TimeUtil.h"

#include <windows.h>
#include <winhttp.h>

#include <vector>

namespace usage {
namespace {

const wchar_t* const kApiHost = L"api.anthropic.com";
const wchar_t* const kApiPath = L"/api/oauth/usage";
const wchar_t* const kOAuthBetaHeader = L"oauth-2025-04-20";
const wchar_t* const kDefaultUserAgent = L"TrafficMonitor-ClaudeUsage/1.0";

// 超时（毫秒）。cship 是状态栏程序所以用 1.5s，这里跑在后台线程，
// 可以给得宽松一些，避免网络抖动时频繁显示错误。
const DWORD kResolveTimeout = 5000;
const DWORD kConnectTimeout = 5000;
const DWORD kSendTimeout = 5000;
const DWORD kReceiveTimeout = 8000;

const DWORD kMaxResponseBytes = 1 * 1024 * 1024;

/** HINTERNET 的 RAII 包装 */
class Handle
{
public:
    Handle() = default;
    explicit Handle(HINTERNET h) : m_h(h) {}
    ~Handle() { Reset(); }

    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;

    void Reset(HINTERNET h = nullptr)
    {
        if (m_h != nullptr)
            ::WinHttpCloseHandle(m_h);
        m_h = h;
    }

    HINTERNET Get() const { return m_h; }
    explicit operator bool() const { return m_h != nullptr; }

private:
    HINTERNET m_h{ nullptr };
};

std::wstring GetEnvVar(const wchar_t* name)
{
    const DWORD needed = ::GetEnvironmentVariableW(name, nullptr, 0);
    if (needed == 0)
        return std::wstring();
    std::vector<wchar_t> buffer(needed);
    const DWORD written = ::GetEnvironmentVariableW(name, buffer.data(), needed);
    if (written == 0 || written >= needed)
        return std::wstring();
    return std::wstring(buffer.data(), written);
}

/** 把 "http://host:port/" 这种形式砍成 WinHttpOpen 要的 "host:port" */
std::wstring StripProxyScheme(const std::wstring& raw)
{
    std::wstring value = raw;
    const size_t scheme_end = value.find(L"://");
    if (scheme_end != std::wstring::npos)
        value = value.substr(scheme_end + 3);
    const size_t slash = value.find(L'/');
    if (slash != std::wstring::npos)
        value = value.substr(0, slash);
    return value;
}

/**
 * 按 https_proxy / http_proxy / all_proxy（大小写都认）取用户配置的代理地址。
 * WinHTTP 不像 curl / Node / Python 那样会自动读这几个环境变量——那是那些
 * 工具自己的约定，Windows 系统层面不认。不自己读、自己传给 WinHttpOpen 的话，
 * 配了本地代理（Clash/V2Ray 之类，很多人用它们走系统代理或仅设了这几个环境
 * 变量）的用户，插件这边的请求会直连出去；实测 /api/oauth/usage 这个未公开
 * 接口对直连 IP 更敏感，直连时拿同一个有效 token 稳定 403 Request not allowed，
 * 走代理立刻 200——跟 token 是否过期无关。
 */
std::wstring GetProxyFromEnv()
{
    const wchar_t* const names[] = {
        L"https_proxy", L"HTTPS_PROXY", L"http_proxy", L"HTTP_PROXY",
        L"all_proxy", L"ALL_PROXY",
    };
    for (const wchar_t* name : names)
    {
        const std::wstring value = GetEnvVar(name);
        if (!value.empty())
            return StripProxyScheme(value);
    }
    return std::wstring();
}

/** 读取整个文件为字节串。失败返回 false。 */
bool ReadWholeFile(const std::wstring& path, std::string& out)
{
    HANDLE file = ::CreateFileW(path.c_str(), GENERIC_READ,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;

    LARGE_INTEGER size{};
    if (!::GetFileSizeEx(file, &size) || size.QuadPart <= 0 || size.QuadPart > 4 * 1024 * 1024)
    {
        ::CloseHandle(file);
        return false;
    }

    out.resize(static_cast<size_t>(size.QuadPart));
    DWORD total_read = 0;
    while (total_read < out.size())
    {
        DWORD chunk = 0;
        if (!::ReadFile(file, &out[total_read],
                        static_cast<DWORD>(out.size() - total_read), &chunk, nullptr) ||
            chunk == 0)
        {
            ::CloseHandle(file);
            return false;
        }
        total_read += chunk;
    }
    ::CloseHandle(file);
    return true;
}

/** 就地清零一段字符串占用的内存，避免 token 残留在进程内存里 */
void WipeString(std::string& s)
{
    if (!s.empty())
        ::SecureZeroMemory(&s[0], s.size());
    s.clear();
}

void WipeWString(std::wstring& s)
{
    if (!s.empty())
        ::SecureZeroMemory(&s[0], s.size() * sizeof(wchar_t));
    s.clear();
}

std::wstring Utf8ToWide(const std::string& utf8)
{
    if (utf8.empty())
        return std::wstring();
    const int needed = ::MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(),
                                             static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0)
        return std::wstring();
    std::wstring result(static_cast<size_t>(needed), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()),
                          &result[0], needed);
    return result;
}

/** 从凭据 JSON 中取出 claudeAiOauth.accessToken */
bool ExtractAccessToken(const std::string& json_text, std::string& out_token)
{
    mjson::Value root;
    if (!mjson::Parse(json_text, root))
        return false;
    const mjson::Value* oauth = root.FindObject("claudeAiOauth");
    if (oauth == nullptr)
        return false;
    std::string token;
    if (!oauth->GetString("accessToken", token) || token.empty())
        return false;
    out_token.swap(token);
    return true;
}

/** 解析形如 {"utilization": 47.0, "resets_at": "..."} 的窗口对象 */
void ReadPeriod(const mjson::Value& root, const char* key, Period& out)
{
    const mjson::Value* node = root.FindObject(key);
    if (node == nullptr)
        return;   // 键缺失或为 null —— 该窗口对本账号不适用

    double utilization = 0.0;
    if (!node->GetNumber("utilization", utilization))
        return;

    out.present = true;
    out.utilization = utilization;

    std::string resets_at;
    if (node->GetString("resets_at", resets_at))
    {
        time_t epoch = 0;
        if (timeutil::Iso8601ToEpoch(resets_at, epoch))
            out.resets_at = epoch;
    }
}

/**
 * 从错误响应中提取可读信息。
 * Anthropic 的错误体形如 {"type":"error","error":{"type":"...","message":"..."}}，
 * 解析不出来时退回到原始正文的前若干字符。
 */
std::wstring DescribeErrorBody(const std::string& body)
{
    if (body.empty())
        return std::wstring();

    mjson::Value root;
    if (mjson::Parse(body, root))
    {
        if (const mjson::Value* error = root.FindObject("error"))
        {
            std::string message;
            std::string type;
            error->GetString("message", message);
            error->GetString("type", type);
            if (!message.empty())
                return Utf8ToWide(message);
            if (!type.empty())
                return Utf8ToWide(type);
        }
    }

    std::string snippet = body.substr(0, 200);
    // 去掉换行，避免把提示框撑得太乱
    for (char& c : snippet)
    {
        if (c == '\r' || c == '\n')
            c = ' ';
    }
    return Utf8ToWide(snippet);
}

// 前向声明：HttpGetTo 实际实现靠下面 GetUserAgent / DescribeWinHttpError /
// ReadRetryAfter，这些函数原本排在 HttpGet 之后；三方 fetch 把 HttpGetTo 提到
// 上方来用，所以需要这些前向声明。
std::wstring GetUserAgent();
std::wstring DescribeWinHttpError(DWORD code);
int ReadRetryAfter(HINTERNET request);
bool HttpGetTo(const std::wstring& host, const std::wstring& path,
               const std::wstring& bearer_token, DWORD& out_status,
               int& out_retry_after, std::string& out_body, std::wstring& out_error);


/** 执行一次 HTTPS GET（默认打官方 api.anthropic.com）。三方 fetch 用 HttpGetTo。 */
bool HttpGet(const std::wstring& bearer_token, DWORD& out_status,
             int& out_retry_after, std::string& out_body, std::wstring& out_error)
{
    return HttpGetTo(kApiHost, kApiPath, bearer_token, out_status,
                     out_retry_after, out_body, out_error);
}

bool HttpGetTo(const std::wstring& host, const std::wstring& path,
               const std::wstring& bearer_token, DWORD& out_status,
               int& out_retry_after, std::string& out_body, std::wstring& out_error)
{
    const std::wstring user_agent = GetUserAgent();
    const std::wstring env_proxy = GetProxyFromEnv();

    Handle session;
    if (!env_proxy.empty())
    {
        session.Reset(::WinHttpOpen(user_agent.c_str(), WINHTTP_ACCESS_TYPE_NAMED_PROXY,
                                    env_proxy.c_str(), WINHTTP_NO_PROXY_BYPASS, 0));
    }
    if (!session)
    {
        session.Reset(::WinHttpOpen(user_agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    }
    if (!session)
    {
        // 较老的系统不支持 AUTOMATIC_PROXY，退回到系统默认代理配置
        session.Reset(::WinHttpOpen(user_agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    }
    if (!session)
    {
        out_error = DescribeWinHttpError(::GetLastError());
        return false;
    }

    ::WinHttpSetTimeouts(session.Get(), kResolveTimeout, kConnectTimeout,
                         kSendTimeout, kReceiveTimeout);

    // 我们没有主动发 Accept-Encoding，但服务端仍可能返回压缩内容。
    // 打开自动解压，拿到的就一定是明文 JSON。老系统不支持时忽略失败即可。
    DWORD decompression = WINHTTP_DECOMPRESSION_FLAG_ALL;
    ::WinHttpSetOption(session.Get(), WINHTTP_OPTION_DECOMPRESSION,
                       &decompression, sizeof(decompression));

    Handle connect(::WinHttpConnect(session.Get(), host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connect)
    {
        out_error = DescribeWinHttpError(::GetLastError());
        return false;
    }

    Handle request(::WinHttpOpenRequest(connect.Get(), L"GET", path.c_str(), nullptr,
                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                        WINHTTP_FLAG_SECURE));
    if (!request)
    {
        out_error = DescribeWinHttpError(::GetLastError());
        return false;
    }

    std::wstring headers;
    headers += L"Authorization: Bearer ";
    headers += bearer_token;
    headers += L"\r\nanthropic-beta: ";
    headers += kOAuthBetaHeader;
    headers += L"\r\nAccept: application/json\r\n";

    const BOOL sent = ::WinHttpSendRequest(request.Get(), headers.c_str(),
                                           static_cast<DWORD>(headers.size()),
                                           WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    WipeWString(headers);
    if (!sent)
    {
        out_error = DescribeWinHttpError(::GetLastError());
        return false;
    }

    if (!::WinHttpReceiveResponse(request.Get(), nullptr))
    {
        out_error = DescribeWinHttpError(::GetLastError());
        return false;
    }

    DWORD status = 0;
    DWORD status_size = sizeof(status);
    if (!::WinHttpQueryHeaders(request.Get(),
                               WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                               WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
                               WINHTTP_NO_HEADER_INDEX))
    {
        out_error = DescribeWinHttpError(::GetLastError());
        return false;
    }
    out_status = status;
    out_retry_after = ReadRetryAfter(request.Get());

    out_body.clear();
    for (;;)
    {
        DWORD available = 0;
        if (!::WinHttpQueryDataAvailable(request.Get(), &available))
        {
            out_error = DescribeWinHttpError(::GetLastError());
            return false;
        }
        if (available == 0)
            break;
        if (out_body.size() + available > kMaxResponseBytes)
        {
            out_error = L"响应内容异常过大";
            return false;
        }

        const size_t offset = out_body.size();
        out_body.resize(offset + available);
        DWORD read = 0;
        if (!::WinHttpReadData(request.Get(), &out_body[offset], available, &read))
        {
            out_error = DescribeWinHttpError(::GetLastError());
            return false;
        }
        out_body.resize(offset + read);
        if (read == 0)
            break;
    }
    return true;
}

std::wstring DescribeWinHttpError(DWORD code)
{
    switch (code)
    {
    case ERROR_WINHTTP_TIMEOUT:
        return L"请求超时";
    case ERROR_WINHTTP_NAME_NOT_RESOLVED:
        return L"无法解析 api.anthropic.com";
    case ERROR_WINHTTP_CANNOT_CONNECT:
        return L"无法连接到 api.anthropic.com";
    case ERROR_WINHTTP_CONNECTION_ERROR:
        return L"连接被中断";
    case ERROR_WINHTTP_SECURE_FAILURE:
        return L"TLS 握手失败";
    default:
    {
        wchar_t buffer[64]{};
        _snwprintf_s(buffer, _TRUNCATE, L"网络错误（代码 %lu）", code);
        return buffer;
    }
    }
}

/**
 * 请求使用的 User-Agent。
 * 少数代理/网关会按 User-Agent 做拦截或限流，允许用环境变量
 * CLAUDE_USAGE_MONITOR_UA 覆盖，便于排查这类问题。
 */
std::wstring GetUserAgent()
{
    const std::wstring override_ua = GetEnvVar(L"CLAUDE_USAGE_MONITOR_UA");
    return override_ua.empty() ? std::wstring(kDefaultUserAgent) : override_ua;
}

/** 读取 Retry-After 响应头（秒）。没有该头或无法解析时返回 0。 */
int ReadRetryAfter(HINTERNET request)
{
    wchar_t buffer[64]{};
    DWORD size = sizeof(buffer);
    if (!::WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM,
                               L"Retry-After", buffer, &size, WINHTTP_NO_HEADER_INDEX))
    {
        return 0;
    }
    const long seconds = ::wcstol(buffer, nullptr, 10);
    if (seconds <= 0 || seconds > 3600)
        return 0;
    return static_cast<int>(seconds);
}

}   // namespace

// 三方提供方专用 fetch：minimaxi.com ——
//   GET <host>/v1/token_plan/remains
//   Authorization: Bearer <ANTHROPIC_AUTH_TOKEN>
//
// host 从用户配置的 ANTHROPIC_BASE_URL 里抽出来（常见两种：api.minimaxi.com
// 和 www.minimaxi.com 都通，但用用户自己的更稳）；找不到匹配的 host 才退回
// www.minimaxi.com 兜底。
//
// 响应形态没官方文档：典型 shape 是
//   {"base_resp":{"status_code":0,"status_msg":""},"data":{"current_credit":X,...}}
// 鉴权失败时 base_resp.status_code 是 1004，data 整个字段缺失——这种不算
// 「成功取到」，要原样把 status_msg 透出去。
//   此处解析走两种思路：
//     1) 顶层或 data / plan / usage / result 任一 wrapper 下，能找到剩余+总量
//        → 算出已用百分比
//     2) 直接拿到 utilization / used_percent / usage 等百分比字段
//   字段名按 minimax 文档常见命名给一长串候选，命中其一即可。
//
// 返回 true 表示成功取到数据并填到 result.data；false 表示「不适用 / 失败」
// 让调用方继续走 ThirdParty 兜底。
namespace {

/** 从 "https://api.minimaxi.com/anthropic" 抽 host "api.minimaxi.com"。失败返回空。 */
std::wstring ExtractHostFromUrl(const std::wstring& url)
{
    if (url.empty())
        return std::wstring();

    constexpr const wchar_t* kSchemes[] = { L"https://", L"http://" };
    size_t pos = std::wstring::npos;
    for (const wchar_t* scheme : kSchemes)
    {
        const size_t p = url.find(scheme);
        if (p == 0)
        {
            pos = wcslen(scheme);
            break;
        }
    }
    if (pos == std::wstring::npos)
        return std::wstring();

    const size_t end = url.find(L'/', pos);
    const size_t host_len = (end == std::wstring::npos) ? url.size() - pos : end - pos;
    if (host_len == 0)
        return std::wstring();

    std::wstring host = url.substr(pos, host_len);
    if (host.front() == L'[')   // [::1]:port 这种 IPv6 literal，留着即可
        return host;
    if (host.front() == L'.')
        return std::wstring();
    return host;
}

/** UTF-8 body 的前 N 字节截断回显，便于排查接口字段不识别的问题 */
std::wstring PreviewBody(const std::string& body, size_t max_bytes = 200)
{
    std::string snippet = body.substr(0, std::min(body.size(), max_bytes));
    for (char& c : snippet)
    {
        if (c == '\r' || c == '\n')
            c = ' ';
    }
    return Utf8ToWide(snippet);
}

}   // namespace

bool TryFetchMinimax(const std::wstring& base_url,
                     const ProviderConfig& cfg, Result& result)
{
    // mode=minimax 时，base_url 可能为空（用户没设 ANTHROPIC_BASE_URL）——这种情况
    // 也照样走 minimax 路径。auto 模式下还是要靠 base_url 命中 minimaxi.com 才走。
    const bool mode_forces_minimax = (cfg.mode == ProviderMode::Minimax);
    if (!mode_forces_minimax)
    {
        if (base_url.find(L"minimaxi.com") == std::wstring::npos &&
            base_url.find(L"minimax.com") == std::wstring::npos)
            return false;
    }

    // token 优先级——ini > env。ini 是显式配置，不依赖 TrafficMonitor 启动链
    // 能否继承到 ANTHROPIC_AUTH_TOKEN（Listary / 计划任务 / 各种 launcher
    // 只继承 User/Machine 级 env，进程级 env 一律丢失）。
    std::wstring token = cfg.minimax_token;
    if (token.empty())
        token = GetEnvVar(L"ANTHROPIC_AUTH_TOKEN");
    if (token.empty())
        token = GetEnvVar(L"ANTHROPIC_API_KEY");
    if (token.empty())
        return false;

    // host 优先级——ini > BASE_URL 抽取 > www. 兜底
    std::wstring host = cfg.minimax_host;
    if (host.empty())
        host = ExtractHostFromUrl(base_url);
    if (host.empty())
        host = L"www.minimaxi.com";

    DWORD status = 0;
    int retry_after = 0;
    std::string body;
    std::wstring network_error;
    const bool ok = HttpGetTo(host, L"/v1/token_plan/remains",
                              token, status, retry_after, body, network_error);
    WipeWString(token);   // token 用完即焚
    if (!ok)
    {
        result.status = Status::NetworkError;
        result.message = L"minimaxi 用量接口连接失败（" + host + L"）：" + network_error;
        return true;
    }
    if (status != 200)
    {
        result.status = Status::HttpError;
        const std::wstring preview = PreviewBody(body);
        result.message = L"minimaxi 用量接口返回 HTTP " + std::to_wstring(status);
        if (!preview.empty())
            result.message += L"\n" + preview;
        return true;
    }

    mjson::Value root;
    if (!mjson::Parse(body, root))
    {
        result.status = Status::ParseError;
        result.message = L"minimaxi 用量接口返回的内容无法解析：" + PreviewBody(body);
        return true;
    }

    // 先看 base_resp.status_code：minimaxi 系接口成功响应都带 status_code==0；
    // 非 0 表示鉴权失败、欠费、限流等异常，data 经常缺字段，必须当错误返回。
    if (const mjson::Value* base_resp = root.FindObject("base_resp"))
    {
        double code = -1.0;
        std::string msg;
        base_resp->GetNumber("status_code", code);
        base_resp->GetString("status_msg", msg);
        if (code != 0.0)
        {
            result.status = Status::HttpError;
            result.message = L"minimaxi 用量接口返回业务错误";
            if (code >= 0)
            {
                wchar_t num[32]{};
                _snwprintf_s(num, _TRUNCATE, L"（code %.0f）", code);
                result.message += num;
            }
            if (!msg.empty())
                result.message += L"\n" + Utf8ToWide(msg);
            return true;
        }
    }

    // 宽松解析：尝试多种字段组合
    double remaining = -1.0;
    double total = -1.0;
    double used_percent = -1.0;
    // minimax 系响应里给的是「剩余百分比」字段（current_interval_remaining_percent
    // / current_weekly_remaining_percent），值域 0~100，表示还剩多少；利用率 = 100 - 这个。
    double interval_remaining_percent = -1.0;
    double weekly_remaining_percent = -1.0;

    auto try_number = [&](const mjson::Value* v, const char* name, double& out) {
        if (v == nullptr) return;
        const mjson::Value* child = v->Find(name);
        if (child != nullptr && child->type == mjson::Value::T_NUMBER)
            out = child->number;
    };

    auto fill_from = [&](const mjson::Value* v) {
        if (remaining < 0) try_number(v, "remaining", remaining);
        if (remaining < 0) try_number(v, "remain", remaining);
        if (remaining < 0) try_number(v, "remaining_credits", remaining);
        if (remaining < 0) try_number(v, "left", remaining);
        if (remaining < 0) try_number(v, "current_credit", remaining);
        if (remaining < 0) try_number(v, "credit_remaining", remaining);
        if (remaining < 0) try_number(v, "credit_left", remaining);
        if (remaining < 0) try_number(v, "available", remaining);
        if (remaining < 0) try_number(v, "available_credit", remaining);

        if (total < 0) try_number(v, "total", total);
        if (total < 0) try_number(v, "total_credits", total);
        if (total < 0) try_number(v, "limit", total);
        if (total < 0) try_number(v, "quota", total);
        if (total < 0) try_number(v, "total_credit", total);
        if (total < 0) try_number(v, "credit_total", total);
        if (total < 0) try_number(v, "credit_limit", total);
        if (total < 0) try_number(v, "max_credit", total);

        if (used_percent < 0) try_number(v, "utilization", used_percent);
        if (used_percent < 0) try_number(v, "used_percent", used_percent);
        if (used_percent < 0) try_number(v, "usage", used_percent);
        if (used_percent < 0) try_number(v, "used_ratio", used_percent);
        if (used_percent < 0) try_number(v, "used", used_percent);   // 已用额度，需要 total
        if (used_percent < 0) try_number(v, "used_credit", used_percent);

        if (interval_remaining_percent < 0)
            try_number(v, "current_interval_remaining_percent", interval_remaining_percent);
        if (interval_remaining_percent < 0)
            try_number(v, "interval_remaining_percent", interval_remaining_percent);
        if (weekly_remaining_percent < 0)
            try_number(v, "current_weekly_remaining_percent", weekly_remaining_percent);
        if (weekly_remaining_percent < 0)
            try_number(v, "weekly_remaining_percent", weekly_remaining_percent);
    };

    // 先看顶层
    fill_from(&root);
    // 嵌一层 data / plan / usage / result
    for (const char* wrapper : { "data", "plan", "usage", "result" })
    {
        const mjson::Value* w = root.Find(wrapper);
        if (w == nullptr) continue;
        fill_from(w);
    }

    // minimax 形态：根上有 model_remains 数组，每条按 model_name 区分（"general" /
    // "video" 等）。优先取 model_name=="general" 的那条，回退到第一条非空条目。
    // 在该条目下读 current_interval_remaining_percent / current_weekly_remaining_percent。
    if (interval_remaining_percent < 0 || weekly_remaining_percent < 0)
    {
        const mjson::Value* arr = root.Find("model_remains");
        if (arr != nullptr && arr->type == mjson::Value::T_ARRAY && !arr->array.empty())
        {
            const mjson::Value* picked = nullptr;
            for (const mjson::Value& entry : arr->array)
            {
                if (entry.type != mjson::Value::T_OBJECT)
                    continue;
                std::string name;
                entry.GetString("model_name", name);
                if (name == "general")
                {
                    picked = &entry;
                    break;
                }
            }
            if (picked == nullptr)
                picked = &arr->array.front();
            if (picked != nullptr)
                fill_from(picked);
        }
    }

    // 算利用率：优先用 weekly 字段（用作 7d 主显示），退而用 interval（用作 5h 主显示），
    // 最后再用 used_percent / remaining / total 三件套反算。
    double utilization_7d = -1.0;
    double utilization_5h = -1.0;
    if (weekly_remaining_percent >= 0 && weekly_remaining_percent <= 100)
        utilization_7d = 100.0 - weekly_remaining_percent;
    if (interval_remaining_percent >= 0 && interval_remaining_percent <= 100)
        utilization_5h = 100.0 - interval_remaining_percent;

    auto compute_from_triple = [&](double up, double rem, double tot) -> double {
        if (up >= 0 && up <= 100) return up;
        if (up > 0 && tot > 0) { const double p = up / tot * 100.0; if (p >= 0 && p <= 100) return p; }
        if (rem >= 0 && tot > 0) return (1.0 - rem / tot) * 100.0;
        return -1.0;
    };

    if (utilization_7d < 0) utilization_7d = compute_from_triple(used_percent, remaining, total);
    if (utilization_5h < 0) utilization_5h = compute_from_triple(used_percent, remaining, total);

    const double utilization = (utilization_7d >= 0) ? utilization_7d : utilization_5h;

    if (utilization < 0 || utilization > 100)
    {
        result.status = Status::ParseError;
        result.message = L"minimaxi 用量接口返回的数据缺少 known 字段：\n" + PreviewBody(body);
        return true;
    }

    // 把 5h / 7d 两个窗口都填上——利用率一样，重置时间也用接口给的 end_time（毫秒）。
    // 没拿到端点时间时兜底为 24h。
    result.data = Data{};
    auto fill_window = [](usage::Period& period, double pct, double end_ms) {
        period.present = true;
        period.utilization = pct;
        period.resets_at = (end_ms > 0) ? static_cast<time_t>(end_ms / 1000)
                                        : ::time(nullptr) + 86400;
    };
    {
        const mjson::Value* arr = root.Find("model_remains");
        const mjson::Value* picked = nullptr;
        if (arr != nullptr && arr->type == mjson::Value::T_ARRAY && !arr->array.empty())
        {
            for (const mjson::Value& entry : arr->array)
            {
                if (entry.type != mjson::Value::T_OBJECT) continue;
                std::string name;
                entry.GetString("model_name", name);
                if (name == "general") { picked = &entry; break; }
            }
            if (picked == nullptr) picked = &arr->array.front();
        }
        double interval_end_ms = 0;
        double weekly_end_ms = 0;
        if (picked != nullptr)
        {
            try_number(picked, "end_time", interval_end_ms);
            try_number(picked, "weekly_end_time", weekly_end_ms);
        }

        if (utilization_5h >= 0)
            fill_window(result.data.five_hour, utilization_5h, interval_end_ms);
        if (utilization_7d >= 0)
            fill_window(result.data.seven_day, utilization_7d, weekly_end_ms);
    }

    result.status = Status::Ok;
    result.message.clear();
    return true;
}

std::wstring GetCredentialsPath()
{
    // Claude Code 支持用 CLAUDE_CONFIG_DIR 改写配置目录；未设置时用 ~/.claude
    std::wstring dir = GetEnvVar(L"CLAUDE_CONFIG_DIR");
    if (dir.empty())
    {
        std::wstring home = GetEnvVar(L"USERPROFILE");
        if (home.empty())
            return std::wstring();
        dir = home + L"\\.claude";
    }
    if (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/'))
        dir.pop_back();
    return dir + L"\\.credentials.json";
}

bool ParseUsageJson(const std::string& json, Data& out)
{
    mjson::Value root;
    if (!mjson::Parse(json, root) || root.type != mjson::Value::T_OBJECT)
        return false;

    ReadPeriod(root, "five_hour", out.five_hour);
    ReadPeriod(root, "seven_day", out.seven_day);
    ReadPeriod(root, "seven_day_opus", out.seven_day_opus);
    ReadPeriod(root, "seven_day_sonnet", out.seven_day_sonnet);

    if (const mjson::Value* extra = root.FindObject("extra_usage"))
    {
        out.extra.present = true;
        extra->GetBool("is_enabled", out.extra.enabled);
        extra->GetNumber("monthly_limit", out.extra.monthly_limit);
        extra->GetNumber("used_credits", out.extra.used_credits);
        extra->GetNumber("utilization", out.extra.utilization);
    }
    return true;
}

/**
 * 演示模式：设置环境变量 CLAUDE_USAGE_MONITOR_DEMO="85,42" 后不再访问接口，
 * 直接产出 5 小时窗口 85%、7 天窗口 42% 的假数据。
 *
 * 用来预览阈值颜色和进度条的效果——否则要等真的用到 80% 额度才看得到危险色。
 * 解析失败时返回 false，照常走真实取数流程。
 */
bool TryDemoData(Data& out)
{
    const std::wstring spec = GetEnvVar(L"CLAUDE_USAGE_MONITOR_DEMO");
    if (spec.empty())
        return false;

    wchar_t* end = nullptr;
    const double five = ::wcstod(spec.c_str(), &end);
    if (end == spec.c_str())
        return false;
    while (end != nullptr && (*end == L',' || *end == L' '))
        ++end;
    const double seven = (end != nullptr && *end != L'\0') ? ::wcstod(end, nullptr) : five;

    const time_t now = ::time(nullptr);
    out = Data{};
    out.five_hour.present = true;
    out.five_hour.utilization = five;
    out.five_hour.resets_at = now + 6600;              // 1h50m
    out.seven_day.present = true;
    out.seven_day.utilization = seven;
    out.seven_day.resets_at = now + 3 * 86400 + 7200;  // 3d2h
    return true;
}

Result Fetch(const ProviderConfig& cfg)
{
    Result result;

    if (TryDemoData(result.data))
    {
        result.status = Status::Ok;
        return result;
    }

    // mode=agy：直接读取本地 Google Antigravity CLI (agy) 额度快照，无需联网。
    if (cfg.mode == ProviderMode::Agy)
    {
        agy::Config agy_cfg;
        agy_cfg.snapshot_path = cfg.agy_snapshot_path;
        agy_cfg.five_hour_bucket = cfg.agy_five_hour_bucket;
        agy_cfg.seven_day_bucket = cfg.agy_seven_day_bucket;
        return agy::ToUsageResult(agy::LoadSnapshot(agy_cfg));
    }

    // mode=official：强制走 OAuth，不管 BASE_URL 指向哪里（用户切回官方时用）。
    if (cfg.mode == ProviderMode::Official)
    {
        // 直接走下面的 OAuth 取数逻辑——跳到 fallthrough
    }
    else
    {
        // mode=minimax 或 auto：先看 BASE_URL。
        const std::wstring anthropic_base = GetEnvVar(L"ANTHROPIC_BASE_URL");

        const bool looks_official =
            (cfg.mode == ProviderMode::Official) ||
            (!anthropic_base.empty() &&
             anthropic_base.find(L"anthropic.com") != std::wstring::npos);

        if (!looks_official)
        {
            // 已知提供方：minimaxi.com — GET https://api.minimaxi.com/v1/token_plan/remains
            // Authorization: Bearer <token>，返回 model_remains[] 额度数组。
            if (TryFetchMinimax(anthropic_base, cfg, result))
                return result;

            // 没启用 minimax 但 BASE_URL 指向别处——给 ThirdParty 兜底
            // （仅 auto 模式会到这里，minimax 模式下 token 缺失应让 TryFetchMinimax 报原因）
            if (cfg.mode == ProviderMode::Auto && !anthropic_base.empty())
            {
                result.status = Status::ThirdParty;
                result.base_url = anthropic_base;
                result.message = L"检测到 ANTHROPIC_BASE_URL 指向非 Anthropic 官方端点。"
                                 L"三方模型不走 OAuth 用量接口，本插件无法读取额度。";
                return result;
            }
        }
    }

    const std::wstring credentials_path = GetCredentialsPath();
    if (credentials_path.empty())
    {
        result.status = Status::NoCredentials;
        result.message = L"无法确定用户主目录，找不到 Claude 凭据";
        return result;
    }

    std::string credentials_text;
    if (!ReadWholeFile(credentials_path, credentials_text))
    {
        result.status = Status::NoCredentials;
        result.message = L"未找到凭据文件：" + credentials_path +
                         L"\n请先在 Claude Code 中登录";
        return result;
    }

    std::string token_utf8;
    const bool has_token = ExtractAccessToken(credentials_text, token_utf8);
    WipeString(credentials_text);
    if (!has_token)
    {
        result.status = Status::BadCredentials;
        result.message = L"凭据文件中读不到 claudeAiOauth.accessToken\n请在 Claude Code 中重新登录";
        return result;
    }

    std::wstring token = Utf8ToWide(token_utf8);
    WipeString(token_utf8);

    DWORD http_status = 0;
    int retry_after = 0;
    std::string body;
    std::wstring network_error;
    const bool ok = HttpGet(token, http_status, retry_after, body, network_error);
    WipeWString(token);

    if (!ok)
    {
        result.status = Status::NetworkError;
        result.message = network_error;
        return result;
    }

    if (http_status != 200)
    {
        const std::wstring detail = DescribeErrorBody(body);

        if (http_status == 401 || http_status == 403)
        {
            result.status = Status::Unauthorized;
            result.message = L"访问被拒绝（HTTP " + std::to_wstring(http_status) + L"）" +
                             (detail.empty() ? std::wstring() : L"：" + detail) +
                             L"\n如果令牌确实过期，请在 Claude Code 中重新登录；"
                             L"如果 Claude Code 本身用得正常，更可能是本机配了代理"
                             L"（如 Clash/V2Ray）而本插件没走代理——检查 https_proxy 环境变量";
        }
        else if (http_status == 429)
        {
            // 用量接口的限流比较紧，多个客户端（Claude Code、cship、本插件）
            // 共用同一个账号时容易撞上。这不是配置错误，退避后重试即可。
            result.status = Status::RateLimited;
            result.retry_after = retry_after;
            result.message = L"请求过于频繁（HTTP 429）";
            result.message += (retry_after > 0)
                                  ? L"，将在 " + std::to_wstring(retry_after) + L" 秒后重试"
                                  : L"，稍后自动重试";
        }
        else
        {
            result.status = Status::HttpError;
            result.message = L"接口返回 HTTP " + std::to_wstring(http_status);
        }

        if (!detail.empty())
            result.message += L"\n" + detail;
        return result;
    }

    if (!ParseUsageJson(body, result.data))
    {
        result.status = Status::ParseError;
        result.message = L"接口返回的内容无法解析";
        return result;
    }

    result.status = Status::Ok;
    return result;
}

}   // namespace usage
