/*
 * Claude 用量数据的获取。
 *
 * 取数路径完全对齐 cship（https://github.com/stephenleo/cship）：
 *   1. 读取 %USERPROFILE%\.claude\.credentials.json
 *      （若设置了 CLAUDE_CONFIG_DIR 则以该目录为准）
 *   2. 从中取出 claudeAiOauth.accessToken
 *   3. GET https://api.anthropic.com/api/oauth/usage
 *      Authorization: Bearer <token>
 *      anthropic-beta: oauth-2025-04-20
 *   4. 解析 five_hour / seven_day / seven_day_opus / seven_day_sonnet / extra_usage
 *
 * access token 只在一次请求期间以局部变量形式存在，用完立刻清零，
 * 不写入任何缓存、配置或日志。
 *
 * 代理：WinHTTP 不像 curl/Node/Python 那样自动认 https_proxy/http_proxy
 * 环境变量，发请求前会先读这几个变量自己传给 WinHttpOpen，没配置时才退回
 * 系统自动代理检测。不这么做的话，配了本地代理（Clash/V2Ray 之类）的用户
 * 这里会直连出去，/api/oauth/usage 对直连 IP 更敏感，稳定 403，跟 token
 * 是否过期无关（真实复现过）。
 */
#pragma once

#include <ctime>
#include <string>

namespace usage {

/** 一个用量窗口 */
struct Period
{
    bool present{ false };          /**< API 是否返回了这个窗口（Enterprise 账号可能全为 null） */
    double utilization{ 0.0 };      /**< 已消耗百分比，0~100 */
    time_t resets_at{ 0 };          /**< 窗口重置的 Unix 纪元秒；0 表示未知 */
};

/** 额外用量（Extra usage / 按量付费额度） */
struct ExtraUsage
{
    bool present{ false };
    bool enabled{ false };
    double monthly_limit{ 0.0 };
    double used_credits{ 0.0 };
    double utilization{ 0.0 };
};

struct Data
{
    Period five_hour;
    Period seven_day;
    Period seven_day_opus;
    Period seven_day_sonnet;
    ExtraUsage extra;
};

enum class Status
{
    Ok,
    NoCredentials,      /**< 找不到 .credentials.json */
    BadCredentials,     /**< 文件存在但取不出 accessToken */
    Unauthorized,       /**< HTTP 401/403——token 过期是一种可能，但也可能是直连被拒
                             （本机配了代理却没传给本插件），别一口咬定是 token 问题 */
    RateLimited,        /**< HTTP 429，请求过于频繁 */
    HttpError,          /**< 其他 HTTP 状态码 */
    NetworkError,       /**< 连接失败 / 超时 */
    ParseError,         /**< 响应不是预期的 JSON */
    ThirdParty,         /**< ANTHROPIC_BASE_URL 指向非官方 Anthropic 端点，本插件无法读 OAuth 用量 */
};

struct Result
{
    Status status{ Status::NetworkError };
    Data data;
    std::wstring message;   /**< 面向用户的中文错误描述，Ok 时为空 */
    std::wstring base_url;  /**< 三方模型时填 ANTHROPIC_BASE_URL 的值，便于在提示里展示 */
    int retry_after{ 0 };   /**< 被限流时服务端建议的等待秒数；0 表示未提供 */
};

/**
 * 提供方选择。Claude Code 通过 ANTHROPIC_BASE_URL 把请求转到自建网关或三方
 * 提供方（minimax / GLM / Kimi / DeepSeek 等）。OAuth 用量接口只挂在官方
 * 的 api.anthropic.com 上，三方网关不会代理——拿到 token 也只会被拒。
 *
 * mode 决定走哪条路径：
 *   auto    默认行为：看 ANTHROPIC_BASE_URL 是不是 anthropic.com，是就走官方
 *           OAuth；否则交给对应提供方专用 fetch；最后兜底 ThirdParty。
 *   official 强制走官方 OAuth，忽略 ANTHROPIC_BASE_URL。
 *   minimax 强制走 minimaxi 用量接口（忽略 ANTHROPIC_BASE_URL）。
 *   agy     读取 Google 本地 Antigravity CLI (agy) 的本地额度快照。
 *
 * minimax 节下的 host/token 优先于同名环境变量——三方提供方的 token 在
 * TrafficMonitor 启动链里不一定能被继承（Listary、计划任务、各类 launcher
 * 都只继承 User/Machine 级 env），写 ini 是最稳的来源。
 */
enum class ProviderMode
{
    Auto,
    Official,
    Minimax,
    Agy,
};

struct ProviderConfig
{
    ProviderMode mode{ ProviderMode::Auto };
    /** minimax 模式专用：默认 api.minimaxi.com，留空走 BASE_URL 抽取或 www. 兜底 */
    std::wstring minimax_host;
    /** minimax 模式专用：Bearer token；空则回退到 ANTHROPIC_AUTH_TOKEN / ANTHROPIC_API_KEY */
    std::wstring minimax_token;
    /** agy 模式 / 独立 agy 显示项专用：本地额度快照路径（留空走 ~/.gemini/antigravity-cli/quota-snapshot.json） */
    std::wstring agy_snapshot_path;
    /** agy 5h 窗口优先桶名（留空自动挑选） */
    std::wstring agy_five_hour_bucket;
    /** agy 7d 窗口优先桶名（留空自动挑选） */
    std::wstring agy_seven_day_bucket;
};

/** 同步获取一次用量。调用者必须在后台线程中调用，本函数会阻塞数秒。 */
Result Fetch(const ProviderConfig& cfg = ProviderConfig{});

/** 供单元测试 / 探针使用：解析一段 API 响应 JSON */
bool ParseUsageJson(const std::string& json, Data& out);

/** 凭据文件的完整路径（用于错误提示） */
std::wstring GetCredentialsPath();

}   // namespace usage
