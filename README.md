<div align="center">

# AI Usage Monitor (Claude Usage Monitor)

**Your Claude, MiniMax, and Google Antigravity (`agy`: Gemini / Claude / GPT) AI quotas — plus what every open AI terminal is doing — right on the Windows taskbar.**

A single self-contained DLL for [TrafficMonitor](https://github.com/zhongyang219/TrafficMonitor) (listed as **AI Usage Monitor** in Plugin Management).
No Node.js, no browser, no second login.

[![Release](https://img.shields.io/github/v/release/littleji/claude-usage-monitor?style=flat-square)](https://github.com/littleji/claude-usage-monitor/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/littleji/claude-usage-monitor/total?style=flat-square)](https://github.com/littleji/claude-usage-monitor/releases)
[![License](https://img.shields.io/badge/license-MIT-blue?style=flat-square)](LICENSE)
[![Platform](https://img.shields.io/badge/Windows-x64%20%7C%20x86-0078d4?style=flat-square&logo=windows)](https://github.com/littleji/claude-usage-monitor/releases/latest)
[![Stars](https://img.shields.io/github/stars/littleji/claude-usage-monitor?style=flat-square)](https://github.com/littleji/claude-usage-monitor/stargazers)

**English** | [简体中文](README.zh-CN.md)

![Claude Usage Monitor on the Windows taskbar](example.png)

</div>

---

## Why

You are deep in a Claude Code session and you want to know two things without breaking flow:

1. **How much quota is left**, and when the window resets.
2. **Which of your six open terminals actually needs you** — one is thinking, one is
   waiting on a permission prompt, one has silently errored out.

Both now live on the taskbar. No alt-tabbing, no `/usage`, no browser tab.

```
● ● ●        5h 21% (1h50m)        7d 47% (3d2h)
 ▲            ▲                     ▲
 three        used in the           used in the
 terminals    5-hour window,        7-day window,
 and their    resets in 1h50m       resets in 3d2h
 states
```

## Features

- **🤖 Multi-model & multi-provider monitoring** — built-in support for **Anthropic Claude official**, **Google Antigravity CLI (`agy`, covering Gemini and third-party `3p-*` Claude/GPT models)**, **MiniMax**, and terminal status monitoring for third-party gateways (OpenRouter, GLM, Kimi, self-hosted proxies). Auto-detect, switch from the right-click menu, or display Claude and `agy` quotas side-by-side on the taskbar.
- **🔋 Live quota on the taskbar** — 5-hour and 7-day windows, percentage used plus a
  live countdown to reset. The countdown ticks every second locally; APIs are polled at
  most once a minute (`agy` reads a local snapshot with zero extra network requests).
- **🚦 Per-terminal status dots** — one colored dot per running Claude Code / `agy` terminal:
  🔵 thinking · 🟡 waiting on you · 🟢 done · 🔴 errored · ⚪ idle. *(This is the part no
  other tool has.)*
- **🎨 Threshold coloring + progress bar** — the bar turns yellow at 60% and red at 80%,
  so you can read your budget without reading a number.
- **🔐 Zero extra credentials** — reuses the local CLI login or official `statusLine`
  snapshot, zeroes tokens out of memory right after use, and never logs or shows them in
  the tooltip.
- **📦 One file, no runtime** — a single DLL. HTTPS via the system's WinHTTP, JSON via a
  ~300-line parser in this repo, CRT statically linked. Drop it in `plugins\` and restart.
- **🖱️ Rich tooltip** — absolute reset times, Opus/Sonnet 7-day sub-quotas, all `agy`
  quota buckets (`gemini-*`, `3p-*`) & `AI Credits`, extra usage, last update time, and
  the exact reason when a fetch fails.

## Supported AI Models & Providers

| Model / Provider | 5h / 7d Quota | Terminal Status Dots | Data Source & Notes |
| --- | :---: | :---: | --- |
| **Anthropic Claude Official** (Claude Code) | ✅ | ✅ | Reuses Claude Code OAuth credentials (`api.anthropic.com`), including Opus / Sonnet 7-day sub-quotas and extra usage |
| **Google Antigravity CLI (`agy`)**<br>(Gemini & `3p-*` Claude / GPT models) | ✅ | ✅ | Synced via official `statusLine` JSON pipe; dedicated taskbar items run side-by-side with Claude and auto-select `gemini-*` or `3p-*` buckets based on the active model |
| **MiniMax** (`minimaxi.com`) | ✅ | ✅ | Built-in `/v1/token_plan/remains` fetcher, auto-detected from `ANTHROPIC_BASE_URL` or switched via right-click menu |
| **Other 3rd-party Models / Gateways**<br>(OpenRouter, GLM, Kimi, custom gateways) | — | ✅ | Tracked via Claude Code hooks with built-in stale-`thinking` watchdog cleanup |

## How it compares

| | **This plugin** | [cship](https://github.com/stephenleo/cship) | [bemaru plugin](https://github.com/bemaru/trafficmonitor-ai-usage-plugin) |
| --- | --- | --- | --- |
| Supported models / sources | **Claude / MiniMax / Google agy (Gemini & 3p)** | Claude OAuth | claude.ai page / Codex |
| Runtime deps | **none** | Rust binary | Node.js 22+, Edge/Chrome |
| Login | reuses local CLI | reuses Claude Code | separate browser login |
| Lives on the taskbar | ✅ | ❌ (terminal) | ✅ |
| Per-terminal status | ✅ (Claude + agy) | ❌ | ❌ |
| Codex usage | ❌ | ❌ | ✅ |

The DLL name and display-item IDs are distinct from the bemaru plugin, so both can be
installed side by side.

---

## Install

**Prerequisite:** [TrafficMonitor](https://github.com/zhongyang219/TrafficMonitor) is already running.

1. Download **[the latest release](https://github.com/littleji/claude-usage-monitor/releases/latest)**
   and unzip `ClaudeUsageMonitor.dll` into TrafficMonitor's `plugins` folder
   (e.g. `D:\tools\TrafficMonitor\plugins\`).
2. Restart TrafficMonitor. *AI Usage Monitor* now appears under
   **Options → Plugin Management**.
3. In **Display settings** (configured separately for the main window and the taskbar
   window), tick the items you want:
   - **Claude 5-hour usage** / **Claude 7-day usage** (supports Auto or right-click switching across Anthropic official / MiniMax / Google agy)
   - **Google agy 5h Usage** / **Google agy 7d Usage** (dedicated slots that sit side-by-side with Claude)
   - **AI Terminal Status (Claude/agy)** (unified status dots for Claude Code and `agy` terminals)

> ⚠️ The DLL's bitness must match `TrafficMonitor.exe` — grab the `x64` zip for the
> normal 64-bit build, `x86` for the 32-bit one.

That's it for the quota items. The **terminal status dots need one extra step** —
see below.

---

## Terminal status dots

The plugin can't see inside the Claude Code process, so Claude Code has to report its own
state. That's what hooks are for: on each event, a small script writes the session's state
to `<CLAUDE_CONFIG_DIR or %USERPROFILE%\.claude>\status\<session_id>.json`, and the plugin
scans that folder once per second. **No extra network requests.**

| Dot | State | When |
| --- | --- | --- |
| ⚪ Gray | Idle | Session opened but nothing submitted yet, or a finished conversation sitting untouched |
| 🔵 Blue | Thinking | A request is in flight and Claude is working |
| 🟡 Yellow | Waiting for you | Claude genuinely needs a decision — permission prompt, MCP input dialog |
| 🟢 Green | Done | The turn finished normally |
| 🔴 Red | Error | The turn was aborted by an API error (rate limit, server error, auth failure) |

Hover the item for a full list: every terminal's state, its working directory, its error
type, and the first 8 characters of its session id. When there are more terminals than
`terminal_max_icons` (default 12), the taskbar shows the first few plus `+N`. When nothing
is running the item reads `No AI running` instead of sitting empty.

### Setting up the hooks

1. The hooks call `claude-hook-status.exe`, a tiny native program shipped in the release
   zip next to the DLL (or built by `build.ps1` into `build\<arch>-Release\`). It starts in
   about 20 ms, versus roughly 400 ms for a PowerShell script — this matters because
   `PostToolUse` runs on every single tool call.
2. Add this to the `hooks` section of `%USERPROFILE%\.claude\settings.json`, replacing
   `<dir>` with the folder containing `claude-hook-status.exe`. If you already have hooks
   configured, append these entries to the matching event arrays rather than replacing the
   block.

```jsonc
{
  "hooks": {
    "SessionStart": [
      { "hooks": [ { "type": "command", "command": "\"<dir>\\claude-hook-status.exe\" SessionStart" } ] }
    ],
    "UserPromptSubmit": [
      { "hooks": [ { "type": "command", "command": "\"<dir>\\claude-hook-status.exe\" UserPromptSubmit" } ] }
    ],
    "PostToolUse": [
      { "hooks": [ { "type": "command", "command": "\"<dir>\\claude-hook-status.exe\" PostToolUse" } ] }
    ],
    "PostToolUseFailure": [
      { "hooks": [ { "type": "command", "command": "\"<dir>\\claude-hook-status.exe\" PostToolUseFailure" } ] }
    ],
    "Notification": [
      { "hooks": [ { "type": "command", "command": "\"<dir>\\claude-hook-status.exe\" Notification" } ] }
    ],
    "Stop": [
      { "hooks": [ { "type": "command", "command": "\"<dir>\\claude-hook-status.exe\" Stop" } ] }
    ],
    "StopFailure": [
      { "hooks": [ { "type": "command", "command": "\"<dir>\\claude-hook-status.exe\" StopFailure" } ] }
    ],
    "SessionEnd": [
      { "hooks": [ { "type": "command", "command": "\"<dir>\\claude-hook-status.exe\" SessionEnd" } ] }
    ]
  }
}
```

3. Restart any Claude Code terminals that are already open — hooks only take effect in
   new sessions.

`tools\claude-hook-status.ps1` does the same job and remains as a fallback if you can't
use the exe (`powershell -NoProfile -ExecutionPolicy Bypass -File "<repo>\tools\claude-hook-status.ps1" -Event <Event>`),
at the cost of the slower startup on every event.

Every terminal you open now adds a dot. Exiting normally (`/exit`, Ctrl+D) fires
`SessionEnd` and cleans up its state file; killing the window instead is also handled —
the state file records the terminal's PID and the plugin drops it as soon as that process
is gone. Sub-agents spawned by the Task tool are deliberately skipped, so background tasks
don't add phantom dots.

Don't want to edit settings.json by hand? The build script can do it. Quit TrafficMonitor
first, then:

```powershell
cd <repo>
.\build.ps1 -Install 'D:\tools\TrafficMonitor\plugins' -SetupHooks -SetupWatchdog
```

`-SetupHooks` copies `claude-hook-status.exe` next to the DLL and merges the eight hooks
into `%USERPROFILE%\.claude\settings.json` (idempotent — this plugin's previous entries,
including old `.ps1` ones, are replaced; other hooks are preserved). `-SetupWatchdog` registers a per-minute
scheduled task — only needed for third-party model users.

### When routing through a third-party model (self-hosted gateway / OpenRouter / GLM / Kimi / etc.)

Against the official Anthropic API, `Stop` fires almost every time and dots cycle through
colors cleanly. Third-party gateways occasionally swallow `stop_reason` or close the
stream early, so the client never recognises the end of the turn and never emits `Stop` —
the dot sticks on blue forever. The hook command already does piggyback cleanup:
each time any hook event fires it scans the status directory and flips any thinking
state older than 5 minutes to done. No extra process, no terminal flash. Next time
you type a prompt in that terminal, the previous stuck turn gets cleaned up.

**No separate scheduled task needed.** `-SetupWatchdog` is for the rare case where a
terminal stays completely idle (no events at all) yet you still want stuck thinking
to be auto-flipped — usually third-party model users don't need it:

```powershell
# Optional install / remove of the scheduled watchdog
Register-ScheduledTask -TaskName 'ClaudeThinkingWatchdog' `
    -Action (New-ScheduledTaskAction -Execute 'powershell.exe' `
        -Argument '-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File "<install>\claude-thinking-watchdog.ps1"') `
    -Trigger (New-ScheduledTaskTrigger -Once -At (Get-Date) `
        -RepetitionInterval (New-TimeSpan -Minutes 1) `
        -RepetitionDuration (New-TimeSpan -Days 3650)) `
    -RunLevel Limited
Unregister-ScheduledTask -TaskName 'ClaudeThinkingWatchdog' -Confirm:$false
```

`-WindowStyle Hidden` suppresses the per-minute PowerShell window flash — but hidden
windows can swallow errors on some PowerShell versions, so it's not the default.

### When using a third-party usage endpoint (minimax, etc.)

The OAuth usage endpoint lives only on the official `api.anthropic.com`; third-party
gateways don't proxy it. The plugin has built-in fetchers for some providers:

- minimax (`api.minimaxi.com` / `www.minimaxi.com`): `GET /v1/token_plan/remains`,
  reads `model_remains[].current_interval_remaining_percent / current_weekly_remaining_percent`
  to derive 5h / 7d utilization. The `general` model takes precedence over `video` etc.

By default the plugin runs in **auto** mode: it inspects `ANTHROPIC_BASE_URL` —
`anthropic.com` → official OAuth; `minimaxi.com` / `minimax.com` → minimax fetcher;
anything else falls back to "third-party" (cannot read usage). Auto mode fails in two
scenarios and you'll need to switch manually:

1. TrafficMonitor is launched by Listary / a scheduled task / another launcher that
   doesn't propagate `ANTHROPIC_AUTH_TOKEN` (anything below User/Machine scope is lost).
2. You frequently swap between accounts (official / minimax).

**Switching provider**: add `[provider]` and `[minimax]` sections to `ClaudeUsage.ini`,
or pick from the right-click menu on the plugin item:

```
Refresh usage now
   Switch to Anthropic Claude
● MiniMax                   ← currently selected
   Switch to Google AGY
   Switch to Auto mode
```

ini config:

```ini
[provider]
mode=minimax              ; auto | official | minimax | agy

[minimax]
host=api.minimaxi.com     ; blank → derive from ANTHROPIC_BASE_URL, fall back to www.
token=                    ; Bearer token; blank → fall back to ANTHROPIC_AUTH_TOKEN / ANTHROPIC_API_KEY
```

After switching, the plugin re-reads the ini and triggers a refresh immediately —
no need to restart TrafficMonitor. The active provider is shown on the first line
of the tooltip (`Provider: minimax third-party`).

### Google local Antigravity CLI (`agy`) support

Uses the official `agy` `statusLine` JSON pipe (no undocumented local RPC probing, no credential reading, zero extra HTTP requests):

- **Dedicated taskbar items**: Enable **Google agy 5h Usage** and **Google agy 7d Usage** in TrafficMonitor's Display Settings to show `agy` quotas side-by-side with Claude/minimax (or switch the existing 5h/7d slots via the right-click menu to `Google agy`).
- **Full quota bucket tooltip**: Lists plan tier, active model, every reported quota bucket (`gemini-5h`, `gemini-weekly`, `3p-5h`, `3p-weekly`, etc.), remaining AI credits, and estimated session cost. When the active model is a third-party model (Claude / GPT), `3p-*` buckets are automatically preferred. Even after `agy` exits, the last snapshot continues counting down locally.
- **Unified terminal status dots**: Active `agy` terminals appear alongside Claude Code dots (`thinking` / `waiting` on tool confirmation / `done` / `error`), tagged `[agy]` with model name in the tooltip, and auto-cleaned via PID when closed.

One-command install & configuration (`%USERPROFILE%\.gemini\antigravity-cli\settings.json`):

```powershell
.\build.ps1 -Install 'D:\tools\TrafficMonitor\plugins' -SetupHooks -SetupAgy
```

> If you already have a custom `statusLine.command`, `-SetupAgy` skips overwriting it unless `-ForceAgyStatusLine` is passed. Note: on Windows, `agy` passes `statusLine.command` through `cmd /c`, which escapes embedded double quotes into `\"` — do **not** wrap the executable path in double quotes (for paths containing spaces, `-SetupAgy` automatically uses an 8.3 short path or generates a space-free `.cmd` wrapper).

Test the local snapshot from CLI via `.\build\x64-Release\Probe.exe --agy`, or customize bucket selection under `[agy]` in `ClaudeUsage.ini`:

```ini
[agy]
snapshot_path=            ; default: %USERPROFILE%\.gemini\antigravity-cli\quota-snapshot.json
five_hour_bucket=         ; blank = auto-pick (active model family > gemini > highest utilization)
seven_day_bucket=         ; blank = auto-pick
```

Curious why each of those seven events is needed, or why the dots are hand-drawn with GDI
instead of emoji? See **[docs/internals.md](docs/internals.md)**.

---

## Configuration

`ClaudeUsage.ini` is generated on first run in TrafficMonitor's plugin config directory
(usually `<TrafficMonitor>\plugins\`). Edit it and restart TrafficMonitor to apply.

```ini
[general]
refresh_interval=60

[display]
custom_draw=1
show_bar=1
warn_threshold=60
critical_threshold=80
bar_color_enabled=1
normal_color=9ECE6A
warn_color=E0AF68
critical_color=F7768E
five_hour_label=5h
five_hour_format={pct}% ({reset})
seven_day_label=7d
seven_day_format={pct}% ({reset})
agy_five_hour_label=agy 5h
agy_five_hour_format={pct}% ({reset})
agy_seven_day_label=agy 7d
agy_seven_day_format={pct}% ({reset})
terminal_stale_minutes=360
terminal_max_icons=12
terminal_thinking_color=3B82F6
terminal_idle_color=9E9E9E

[provider]
mode=auto                ; auto | official | minimax | agy

[minimax]
host=                    ; blank → derive host from ANTHROPIC_BASE_URL
token=                   ; blank → fall back to ANTHROPIC_AUTH_TOKEN / ANTHROPIC_API_KEY

[agy]
snapshot_path=           ; default: %USERPROFILE%\.gemini\antigravity-cli\quota-snapshot.json
five_hour_bucket=        ; blank → auto-pick by active model (e.g. gemini-5h / 3p-5h)
seven_day_bucket=        ; blank → auto-pick by active model (e.g. gemini-weekly / 3p-weekly)
```

<details>
<summary><b>All settings explained</b></summary>

| Key | Default | Description |
| --- | --- | --- |
| `refresh_interval` | `60` | Seconds between API requests; allowed range 60–3600 |
| `custom_draw` | `1` | Whether the plugin draws the item itself. Set `0` to fall back to the host's layout, losing threshold colors and the progress bar |
| `show_bar` | `1` | Draw the progress bar under the text. Skipped automatically if the display area is too short |
| `warn_threshold` | `60` | Percentage at which the bar turns to the warning color |
| `critical_threshold` | `80` | Percentage at which the bar turns to the critical color |
| `bar_color_enabled` | `1` | Color the bar by threshold. Set `0` to make it match the text color |
| `normal_color` | `9ECE6A` | Normal color, `RRGGBB` hex |
| `warn_color` | `E0AF68` | Warning color, also used by the 🟡 "waiting" dot |
| `critical_color` | `F7768E` | Critical color, also used by the 🔴 "error" dot |
| `*_label` | `5h` / `7d` | Item prefix. Leave empty to show only the value |
| `*_format` | `{pct}% ({reset})` | Value format string, see below |
| `terminal_stale_minutes` | `360` | A state file untouched this long is treated as a dead session |
| `terminal_max_icons` | `12` | Max dots on the taskbar; the rest collapse into `+N` |
| `terminal_thinking_color` | `3B82F6` | Color of the 🔵 "thinking" dot |
| `terminal_idle_color` | `9E9E9E` | Color of the ⚪ "idle" dot |

The 🟢 "done" dot reuses `normal_color` — these are the same colors the usage bar uses, so
changing one affects both places.

The text color always follows the skin's foreground color and never changes with the
threshold: red or yellow text on a light background blurs together and is hard to read at
a glance. Threshold coloring shows up in the bar only.

</details>

### Format strings

| Placeholder | Meaning | Example |
| --- | --- | --- |
| `{pct}` | Percentage used, rounded | `21` |
| `{remaining}` | Percentage remaining, rounded | `79` |
| `{reset}` | Time until reset | `4h19m` |
| `{reset_at}` | Local wall-clock reset time | `19:42` or `08-19 09:00` |

```ini
five_hour_format={pct}% ({reset})      ; 5h 21% (4h19m)   default
five_hour_format={pct}% · {reset}      ; 5h 21% · 4h19m   narrower
five_hour_format={pct}%                ; 5h 21%           just the quota
five_hour_format={remaining}% left     ; 5h 79% left      "how much is left" framing
five_hour_format={pct}% →{reset_at}    ; 5h 21% →19:42    absolute reset time
```

The item's width is computed from the worst case (`100%`, `23h59m`), so it stays stable
and doesn't jitter as the value changes.

The remaining time renders as `45m` under an hour, `4h12m` under a day, `3d2h` beyond
that, `?` if the API returned no reset time, and `now` if it has already passed. The value
itself shows `--` before the first successful fetch and `N/A` when the API doesn't return
that window (some Enterprise accounts).

**Double-click** the item to refresh immediately, or pick *Refresh usage now* from the
plugin's right-click menu.

---

## Troubleshooting

`Probe.exe` (built from source, see below) runs the exact same fetch-and-format code as
the plugin but prints to the console. It never prints the token.

```powershell
.\build\x64-Release\Probe.exe --selftest   # offline: JSON, ISO8601, time formatting
.\build\x64-Release\Probe.exe              # hit the API and print usage
```

| Message | Cause and fix |
| --- | --- |
| Credentials file not found | Not logged into Claude Code yet, or `CLAUDE_CONFIG_DIR` points elsewhere |
| Can't read `claudeAiOauth.accessToken` | Credentials file format doesn't match — log into Claude Code again |
| Access token expired (HTTP 401) | Log into Claude Code again. The plugin deliberately doesn't refresh the token itself — renewal is Claude Code's job |
| Too many requests (HTTP 429) | See below |
| Cannot connect to api.anthropic.com | Network/proxy issue. The plugin uses WinHTTP, which respects the system proxy |

<details>
<summary><b>About HTTP 429</b></summary>

`/api/oauth/usage` rate-limits **before authentication** — even a request with no
`Authorization` header at all comes back as:

```json
{ "error": { "type": "rate_limit_error", "message": "Rate limited. Please try again later." } }
```

So this has nothing to do with whether your token is valid. It means the endpoint's quota
for your current egress IP / account is used up — Claude Code, cship, and any other usage
script on the same account all draw from it.

Notably, **running `Probe.exe` while TrafficMonitor already has the plugin loaded usually
gets a 429**, since they share that quota. Quit TrafficMonitor first, or just read the
plugin's tooltip. To confirm the plugin isn't at fault:

```powershell
Invoke-WebRequest https://api.anthropic.com/api/oauth/usage -SkipHttpErrorCheck | Select-Object StatusCode
```

If that returns 429 with no credentials attached, you just have to wait it out. The plugin
backs off automatically (30s, doubling, capped at 10 minutes) and keeps the last good data
on screen meanwhile.

Some proxies block on User-Agent; override it with
`$env:CLAUDE_USAGE_MONITOR_UA = "ureq/3.1.2"` (default is `TrafficMonitor-ClaudeUsage/1.0`).

</details>

<details>
<summary><b>Previewing colors without hitting 60% / 80%</b></summary>

Set `CLAUDE_USAGE_MONITOR_DEMO` to feed percentages in directly, bypassing the API:

```powershell
$env:CLAUDE_USAGE_MONITOR_DEMO = "85,42"   # 5h at 85% (critical), 7d at 42% (normal)
.\build\x64-Release\Probe.exe
```

To preview inside TrafficMonitor, set it as a system environment variable, restart
TrafficMonitor, tune your format and colors, then remove it.

</details>

---

## Build from source

Only the Visual Studio 2022 MSVC C++ toolchain is needed — no MFC, no CMake, no Node.js.

```powershell
.\build.ps1                          # x64 Release, output to build\x64-Release\
.\build.ps1 -Arch x86                # 32-bit
.\build.ps1 -Config Debug            # with debug info
.\build.ps1 -Install <plugins dir>   # install right after building
.\build.ps1 -Arch all -Zip           # release zips for both architectures
```

This produces `ClaudeUsageMonitor.dll` (the plugin), `Probe.exe` (the command-line probe)
and `HostTest.exe` (which loads the DLL exactly the way TrafficMonitor does and drives it
through a full lifecycle, including pixel-level checks of the custom drawing). You can
also open `ClaudeUsageMonitor.sln` in Visual Studio, though it won't build the two tools.

---

## Where the data comes from

```
%USERPROFILE%\.claude\.credentials.json        (or $CLAUDE_CONFIG_DIR)
        │  reads claudeAiOauth.accessToken
        ▼
GET https://api.anthropic.com/api/oauth/usage
        Authorization: Bearer <token>
        anthropic-beta: oauth-2025-04-20
        │
        ▼
{ "five_hour":  { "utilization": 21.0, "resets_at": "..." },
  "seven_day":  { "utilization": 47.5, "resets_at": "..." },
  "seven_day_opus": { ... }, "seven_day_sonnet": { ... },
  "extra_usage": { "is_enabled": true, "monthly_limit": ..., ... } }
```

The access token lives only as a local variable for the duration of one request and is
wiped with `SecureZeroMemory` immediately after. It is never written to a config file,
cache, or log, and never appears in the tooltip. The plugin only ever issues that one GET
and never modifies any Claude Code file.

For the architecture, the design trade-offs, and the reasoning behind each hook event, see
**[docs/internals.md](docs/internals.md)**.

---

## Contributing

Issues and pull requests are welcome — bug reports, TrafficMonitor skin quirks, and
format-string ideas especially. If the plugin is useful to you, a ⭐ helps other Claude
Code users find it.

## Credits

- [TrafficMonitor](https://github.com/zhongyang219/TrafficMonitor) — the host program.
- [cship](https://github.com/stephenleo/cship) — the source of the fetch approach, the
  time formats, and the default color thresholds.

## License

MIT
