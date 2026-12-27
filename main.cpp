#define UNICODE
#define _UNICODE
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <icmpapi.h>
#include <objidl.h>
#include <olectl.h>
#include <stdio.h>
#include <time.h>
#include <string>
#include <vector>
#include <algorithm>
#include "resource.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "msimg32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "comctl32.lib")

// ---------------- 配置 ----------------
struct Config {
    std::wstring targets;
    int interval;
    int failThreshold;
    int recoveryMinutes;
    int countdownSec;
    bool force;
    bool autoStart;
    bool startMin;
    bool dryRun;        // 演练模式：只记录不真关机
    Config() : interval(60), failThreshold(2), recoveryMinutes(5),
               countdownSec(30), force(false), autoStart(false), startMin(false), dryRun(false) {}
};

enum RunState { ST_PAUSED, ST_ONLINE, ST_RECOVERING, ST_SHUTTINGDOWN, ST_DONE };

// ---------------- 设计 Token ----------------
// 全部为原生 COLORREF，无主题依赖；配色经过对比度校准（正文对白底 > 7:1）
namespace U {
    static const COLORREF BG       = RGB(242, 245, 251); // 页面背景
    static const COLORREF CARD     = RGB(255, 255, 255); // 卡片
    static const COLORREF BORDER   = RGB(224, 230, 242); // 卡片描边
    static const COLORREF INPUT_BD = RGB(209, 218, 234); // 输入框描边
    static const COLORREF TEXT     = RGB(28,  37,  51);  // 主文字
    static const COLORREF MUTED    = RGB(116, 128, 148); // 次文字
    static const COLORREF PRIMARY  = RGB(52,  86, 205);  // 品牌主色
    static const COLORREF PRIMARY_L= RGB(88,  122, 238); // 品牌亮色
    static const COLORREF PRIMARY_D= RGB(34,  58, 150);  // 品牌深色
    static const COLORREF GREEN    = RGB(30,  178, 108); // 在线
    static const COLORREF ORANGE   = RGB(232, 145, 20);  // 恢复期
    static const COLORREF RED      = RGB(226, 66,  66);  // 危险
    static const COLORREF GRAY     = RGB(148, 158, 175); // 暂停
}

// ---------------- 全局状态 ----------------
static HINSTANCE g_hInst = NULL;
static HWND g_hwnd = NULL;
static NOTIFYICONDATAW g_nid;
static bool g_trayAdded = false;

static Config g_cfg;
static RunState g_state = ST_ONLINE;
static bool g_monitoring = true;
static bool g_checking = false;
static bool g_shutdownCmdSent = false;
static bool g_exitRequested = false;
static bool g_tipShown = false;
static int g_consecutiveFail = 0;
static time_t g_recoverSince = 0;
static time_t g_shutdownAt = 0;
static time_t g_lastCheck = 0;

static std::wstring g_exeDir;
static std::wstring g_cfgPath;
static std::wstring g_logPath;

// 字体
static HFONT g_font = NULL, g_fontBold = NULL, g_fontSmall = NULL;
static HFONT g_fontBig = NULL, g_fontTitle = NULL;

// 图标
static HICON g_iconApp = NULL;
static HICON g_iconOnline = NULL, g_iconWarn = NULL, g_iconDanger = NULL, g_iconPaused = NULL;

// 控件
static HWND g_hTargets = NULL, g_hInterval = NULL, g_hRecover = NULL, g_hCountdown = NULL;
static HWND g_hForce = NULL, g_hAutoStart = NULL, g_hStartMin = NULL, g_hDryRun = NULL;
static HWND g_hApply = NULL, g_hToggle = NULL, g_hCheckNow = NULL, g_hAbout = NULL, g_hUseGw = NULL;
static HWND g_hClearLog = NULL;
static HWND g_hLog = NULL;
static HWND g_hAboutDlg = NULL;
static HWND g_hAboutOk = NULL;

// 状态视图（供绘制与托盘共用，避免文本分散）
struct StatusView {
    std::wstring title, sub, badge, trayTip;
    COLORREF color;
    double progress;   // 0..1；<0 表示不显示
    HICON icon;
};
static StatusView g_view;

// 布局常量（客户区坐标）
static const int CW = 880, CH = 640;
static const int HDR_H = 78;
static RECT R_HERO  = { 20,  92, 860, 196 };
static RECT R_SET   = { 20, 212, 438, 606 };
static RECT R_LOG   = { 452, 212, 860, 606 };

// 按钮 hover 重绘：每个按钮用 GWLP_USERDATA 保存自己的原始 WndProc，
// 避免全局单例被关于窗口反复覆盖（原设计缺陷）
static HWND g_trackBtn = NULL;

// 绘制双缓冲缓存（窗口固定尺寸，复用 GDI 对象，避免每秒创建/销毁）
static HDC g_memDC = NULL;
static HBITMAP g_memBmp = NULL;

// 运行统计
static time_t g_startTime = 0;
static int g_checkCount = 0;     // 累计检测次数
static int g_offlineCount = 0;   // 累计断网次数
static int g_recoveryCount = 0;  // 累计恢复次数

// 前置声明
static void RefreshStatus();
static void ComputeStatusView();
static void ShowTrayTip(const wchar_t* title, const wchar_t* text, int flags);
static void ApplyAutoStart();
static LRESULT CALLBACK BtnProc(HWND h, UINT m, WPARAM w, LPARAM l);
static void SubclassButton(HWND c);

// ---------------- 字符串工具 ----------------
static std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), NULL, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}
static std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), NULL, 0, NULL, NULL);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, NULL, NULL);
    return s;
}
static std::vector<std::wstring> SplitTargets(const std::wstring& s) {
    std::vector<std::wstring> v; std::wstring cur;
    for (wchar_t c : s) {
        if (c == L',' || c == L';' || c == L' ' || c == L'\r' || c == L'\n' || c == L'\t') {
            if (!cur.empty()) { v.push_back(cur); cur.clear(); }
        } else cur += c;
    }
    if (!cur.empty()) v.push_back(cur);
    return v;
}
static bool ParseBool(const std::wstring& s) {
    return (s == L"True" || s == L"true" || s == L"1" || s == L"TRUE");
}
// 安全/正确性：检测地址只允许字母数字、点、连字符、冒号，长度受限；
// 防止误填空白/注入字符导致解析异常或误判断网
static bool IsValidTarget(const std::wstring& t) {
    if (t.empty() || t.size() > 253) return false;
    for (wchar_t c : t) {
        if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'z') ||
              (c >= L'A' && c <= L'Z') || c == L'.' || c == L'-' || c == L'_' || c == L':'))
            return false;
    }
    return true;
}
static std::wstring BoolStr(bool b) { return b ? L"True" : L"False"; }
static int ClampInt(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

// ---------------- 路径 ----------------
static void InitPaths() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(NULL, buf, MAX_PATH);
    std::wstring full(buf);
    size_t p = full.find_last_of(L"\\/");
    g_exeDir = (p == std::wstring::npos) ? L"" : full.substr(0, p + 1);
    g_cfgPath = g_exeDir + L"config.ini";
    g_logPath = g_exeDir + L"运行日志.log";
}

// ---------------- 配置读写 ----------------
static void LoadConfig() {
    FILE* f = _wfopen(g_cfgPath.c_str(), L"rb");
    if (!f) return;
    fseek(f, 0, SEEK_END); long len = ftell(f); fseek(f, 0, SEEK_SET);
    if (len <= 0) { fclose(f); return; }
    std::string data((size_t)len, '\0');
    fread(&data[0], 1, (size_t)len, f);
    fclose(f);
    std::wstring txt = Utf8ToWide(data);
    if (!txt.empty() && txt[0] == 0xFEFF) txt.erase(0, 1); // 跳过 UTF-8 BOM
    std::vector<std::wstring> lines;
    size_t start = 0;
    while (start <= txt.size()) {
        size_t e = txt.find(L'\n', start);
        if (e == std::wstring::npos) { lines.push_back(txt.substr(start)); break; }
        std::wstring ln = txt.substr(start, e - start);
        if (!ln.empty() && ln.back() == L'\r') ln.pop_back();
        lines.push_back(ln);
        start = e + 1;
    }
    for (const std::wstring& raw : lines) {
        std::wstring ln = raw;
        size_t a = ln.find_first_not_of(L" \t");
        if (a == std::wstring::npos) continue;
        if (ln[a] == L';' || ln[a] == L'#') continue;
        size_t eq = ln.find(L'=');
        if (eq == std::wstring::npos || eq == 0) continue;
        std::wstring key = ln.substr(0, eq), val = ln.substr(eq + 1);
        size_t k0 = key.find_first_not_of(L" \t"), k1 = key.find_last_not_of(L" \t");
        size_t v0 = val.find_first_not_of(L" \t"), v1 = val.find_last_not_of(L" \t");
        if (k0 == std::wstring::npos || v0 == std::wstring::npos) continue;
        key = key.substr(k0, k1 - k0 + 1);
        val = val.substr(v0, v1 - v0 + 1);
        if (key == L"PingTargets") g_cfg.targets = val;
        else if (key == L"CheckIntervalSec") g_cfg.interval = ClampInt(_wtoi(val.c_str()), 5, 3600);
        else if (key == L"FailThreshold") g_cfg.failThreshold = ClampInt(_wtoi(val.c_str()), 1, 10);
        else if (key == L"RecoveryMinutes") g_cfg.recoveryMinutes = ClampInt(_wtoi(val.c_str()), 3, 1440);
        else if (key == L"ShutdownCountdownSec") g_cfg.countdownSec = ClampInt(_wtoi(val.c_str()), 0, 600);
        else if (key == L"ForceCloseApps") g_cfg.force = ParseBool(val);
        else if (key == L"AutoStart") g_cfg.autoStart = ParseBool(val);
        else if (key == L"StartMinimized") g_cfg.startMin = ParseBool(val);
        else if (key == L"DryRun") g_cfg.dryRun = ParseBool(val);
    }
}

static void SaveConfig() {
    std::wstring s;
    s += L"; 断网关机助手配置（程序内修改设置会自动覆盖）\r\n";
    s += L"; PingTargets: 检测地址，多个用逗号分隔，任一连通即视为联网。留空则自动使用网关 IP\r\n";
    s += L"; CheckIntervalSec: 断网检测间隔（秒）\r\n";
    s += L"; FailThreshold: 连续失败几次判定为断网\r\n";
    s += L"; RecoveryMinutes: 断网关机时长/网络恢复期（分钟，最小 3）\r\n";
    s += L"; ShutdownCountdownSec: 关机倒计时（秒），期间联网可取消\r\n";
    s += L"; DryRun: 演练模式，True 时到点只记录日志不真正关机\r\n";
    s += L"PingTargets=" + g_cfg.targets + L"\r\n";
    wchar_t b[64];
    swprintf_s(b, 64, L"CheckIntervalSec=%d\r\n", g_cfg.interval); s += b;
    swprintf_s(b, 64, L"FailThreshold=%d\r\n", g_cfg.failThreshold); s += b;
    swprintf_s(b, 64, L"RecoveryMinutes=%d\r\n", g_cfg.recoveryMinutes); s += b;
    swprintf_s(b, 64, L"ShutdownCountdownSec=%d\r\n", g_cfg.countdownSec); s += b;
    s += L"ForceCloseApps=" + BoolStr(g_cfg.force) + L"\r\n";
    s += L"AutoStart=" + BoolStr(g_cfg.autoStart) + L"\r\n";
    s += L"StartMinimized=" + BoolStr(g_cfg.startMin) + L"\r\n";
    s += L"DryRun=" + BoolStr(g_cfg.dryRun) + L"\r\n";
    FILE* f = _wfopen(g_cfgPath.c_str(), L"wb");
    if (f) { std::string u = WideToUtf8(s); fwrite(u.c_str(), 1, u.size(), f); fclose(f); }
}

// ---------------- 日志 ----------------
static void TruncateLogIfNeeded() {
    FILE* f = _wfopen(g_logPath.c_str(), L"rb");
    if (!f) return;
    fseek(f, 0, SEEK_END); long len = ftell(f);
    if (len < 2L * 1024 * 1024) { fclose(f); return; }
    fseek(f, 0, SEEK_SET);
    std::string data((size_t)len, '\0');
    fread(&data[0], 1, (size_t)len, f);
    fclose(f);
    size_t mid = data.size() / 2;
    size_t nl = data.find('\n', mid);
    std::string keep = (nl == std::string::npos) ? "" : data.substr(nl + 1);
    FILE* w = _wfopen(g_logPath.c_str(), L"wb");
    if (w) { fwrite(keep.c_str(), 1, keep.size(), w); fclose(w); }
}

static void AddLog(const wchar_t* msg) {
    time_t t = time(NULL); struct tm tm; localtime_s(&tm, &t);
    wchar_t line[1200];
    wchar_t ts[32]; wcsftime(ts, 32, L"[%H:%M:%S]", &tm);
    swprintf_s(line, 1200, L"%s %s", ts, msg);
    if (g_hLog && IsWindow(g_hLog)) {
        int n = (int)SendMessageW(g_hLog, LB_ADDSTRING, 0, (LPARAM)line);
        if ((int)SendMessageW(g_hLog, LB_GETCOUNT, 0, 0) > 300)
            SendMessageW(g_hLog, LB_DELETESTRING, 0, 0);
        int cnt = (int)SendMessageW(g_hLog, LB_GETCOUNT, 0, 0);
        SendMessageW(g_hLog, LB_SETTOPINDEX, (WPARAM)(std::max)(0, cnt - 9), 0);
    }
    TruncateLogIfNeeded();
    wchar_t fts[32]; wcsftime(fts, 32, L"[%Y-%m-%d %H:%M:%S]", &tm);
    wchar_t fline[1400]; swprintf_s(fline, 1400, L"%s %s\r\n", fts, msg);
    FILE* f = _wfopen(g_logPath.c_str(), L"ab");
    if (f) { std::string u = WideToUtf8(fline); fwrite(u.c_str(), 1, u.size(), f); fclose(f); }
}
#define LOG(x) AddLog(x)

// ---------------- 网络检测 ----------------
// 注意：GetIpForwardTable 探测缓冲区时，不同 Windows 版本可能返回
// ERROR_BUFFER_OVERFLOW(111) 或 ERROR_INSUFFICIENT_BUFFER(122)，且两次调用间
// 路由表可能变化导致 size 增大。这里一次给足缓冲区 + 循环重试，避免踩坑。
static std::wstring GetDefaultGateway() {
    ULONG size = 16384;  // 初始给足（典型路由表 < 6KB），避免两次调用竞态
    for (int attempt = 0; attempt < 4; ++attempt) {
        std::vector<BYTE> buf(size);
        PMIB_IPFORWARDTABLE tbl = (PMIB_IPFORWARDTABLE)buf.data();
        DWORD ret = GetIpForwardTable(tbl, &size, TRUE);
        if (ret == NO_ERROR) {
            // 多网卡环境下选路由度量最小的默认路由，避免误选虚拟网卡
            DWORD bestMetric = 0xFFFFFFFF;
            DWORD bestHop = 0;
            for (DWORD i = 0; i < tbl->dwNumEntries; ++i) {
                MIB_IPFORWARDROW& r = tbl->table[i];
                if (r.dwForwardDest == 0 && r.dwForwardNextHop != 0) {
                    if (bestHop == 0 || r.dwForwardMetric1 < bestMetric) {
                        bestMetric = r.dwForwardMetric1;
                        bestHop = r.dwForwardNextHop;
                    }
                }
            }
            if (bestHop != 0) {
                IN_ADDR a; a.S_un.S_addr = bestHop;
                char* s = inet_ntoa(a);
                if (s && strcmp(s, "0.0.0.0") != 0) return Utf8ToWide(s);
            }
            return L"";
        }
        // 缓冲区不足：size 已被更新为所需大小，放大后重试
        if (ret == ERROR_INSUFFICIENT_BUFFER || ret == ERROR_BUFFER_OVERFLOW) {
            size += 4096;
            continue;
        }
        return L"";  // 其它错误（如服务未启动）
    }
    return L"";
}

static bool ResolveHost(const std::wstring& host, IN_ADDR& out) {
    std::string h = WideToUtf8(host);
    // 性能：纯 IP 直接 inet_addr，避免每次检测都走 DNS 解析器（网关 IP 是最常见场景）
    out.S_un.S_addr = inet_addr(h.c_str());
    if (out.S_un.S_addr != INADDR_NONE && out.S_un.S_addr != 0) return true;
    addrinfo hints; ZeroMemory(&hints, sizeof(hints));
    hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM; hints.ai_flags = AI_ADDRCONFIG;
    addrinfo* res = NULL;
    if (getaddrinfo(h.c_str(), NULL, &hints, &res) == 0 && res) {
        out = ((sockaddr_in*)res->ai_addr)->sin_addr;
        freeaddrinfo(res);
        return out.S_un.S_addr != 0;
    }
    out.S_un.S_addr = INADDR_NONE;
    return false;
}

static bool PingOne(const std::wstring& host) {
    IN_ADDR addr;
    if (!ResolveHost(host, addr)) return false;
    HANDLE hIcmp = IcmpCreateFile();
    if (hIcmp == INVALID_HANDLE_VALUE) return false;
    char payload[16] = "netoff";
    DWORD replySize = sizeof(ICMP_ECHO_REPLY) + sizeof(payload) + 16;
    std::vector<BYTE> buf(replySize);
    DWORD n = IcmpSendEcho(hIcmp, addr.S_un.S_addr, payload, (WORD)sizeof(payload),
                           NULL, buf.data(), replySize, 1200);
    bool ok = false;
    if (n > 0) {
        ICMP_ECHO_REPLY* r = (ICMP_ECHO_REPLY*)buf.data();
        ok = (r->Status == IP_SUCCESS);
    }
    IcmpCloseHandle(hIcmp);
    return ok;
}

static bool IsOnline(const std::wstring& targetsRaw) {
    std::vector<std::wstring> targets = SplitTargets(targetsRaw);
    if (targets.empty()) return false;
    for (const std::wstring& t : targets) {
        if (PingOne(t)) return true;
    }
    return false;
}

static DWORD WINAPI CheckThread(LPVOID param) {
    std::wstring* targets = (std::wstring*)param;
    bool online = false;
    try { online = IsOnline(*targets); } catch (...) { online = false; }
    delete targets;
    if (g_hwnd && IsWindow(g_hwnd))
        PostMessageW(g_hwnd, WM_CHECKDONE, (WPARAM)(online ? 1 : 0), 0);
    return 0;
}

static void DoCheck() {
    if (g_checking || !g_monitoring) return;
    g_checking = true;
    std::wstring* targets = new std::wstring(g_cfg.targets);
    HANDLE h = CreateThread(NULL, 0, CheckThread, targets, 0, NULL);
    if (!h) { g_checking = false; delete targets; }
    else CloseHandle(h);
}

// ---------------- 关机命令 ----------------
// 安全：用 GetSystemDirectory 定位系统目录的 shutdown.exe，避免 PATH 劫持 / 同目录伪造程序
static std::wstring SystemShutdownPath() {
    wchar_t dir[MAX_PATH] = {0};
    UINT n = GetSystemDirectoryW(dir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return L"C:\\Windows\\System32\\shutdown.exe";
    return std::wstring(dir) + L"\\shutdown.exe";
}
static void RunShutdown(const std::wstring& args) {
    const std::wstring exe = SystemShutdownPath();
    // CreateProcessW 的 lpCommandLine 必须是可写缓冲区
    std::wstring cmd = L"\"" + exe + L"\" " + args;
    std::vector<wchar_t> c(cmd.begin(), cmd.end()); c.push_back(L'\0');
    STARTUPINFOW si; ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si); si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi; ZeroMemory(&pi, sizeof(pi));
    // 第 1 参数显式传应用程序全路径；第 2 参数仍带引号命令行，双保险
    if (CreateProcessW(exe.c_str(), c.data(), NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        if (pi.hThread) CloseHandle(pi.hThread);
        if (pi.hProcess) CloseHandle(pi.hProcess);
    }
}

static void IssueShutdownCountdown() {
    if (g_shutdownCmdSent) return;
    g_shutdownCmdSent = true;
    g_state = ST_SHUTTINGDOWN;
    g_shutdownAt = time(NULL) + g_cfg.countdownSec;
    wchar_t b[256];
    if (g_cfg.dryRun) {
        swprintf_s(b, 256, L"【演练】恢复期结束，网络未恢复，模拟下达关机命令（%d 秒），未真正关机。", g_cfg.countdownSec);
        LOG(b);
        ShowTrayTip(L"演练模式", L"到点未真正关机，仅记录日志。", 1);
    } else {
        swprintf_s(b, 256, L"恢复期结束，网络未恢复，下达关机命令（%d 秒后关机）。", g_cfg.countdownSec);
        LOG(b);
        std::wstring args = L"/s /t ";
        args += std::to_wstring(g_cfg.countdownSec);
        if (g_cfg.force) args += L" /f";
        RunShutdown(args);
        wchar_t tip[160];
        swprintf_s(tip, 160, L"%d 秒后关机；期间联网可取消。", g_cfg.countdownSec);
        ShowTrayTip(L"即将关机", tip, 2);
    }
    RefreshStatus();
    UpdateWindow(g_hwnd);
}

static void CancelSystemShutdown() {
    RunShutdown(L"/a");
}

static std::wstring FormatDuration(double seconds) {
    long s = (long)(seconds + 0.999);
    if (s < 0) s = 0;
    long m = s / 60, sec = s % 60;
    wchar_t b[64];
    if (m >= 60) swprintf_s(b, 64, L"%ld:%02ld:%02ld", m / 60, m % 60, sec);
    else swprintf_s(b, 64, L"%02ld:%02ld", m, sec);
    return b;
}

static void ApplyCheckResult(bool online) {
    if (!g_monitoring || g_state == ST_PAUSED || g_state == ST_DONE) return;
    if (online) {
        if (g_state == ST_RECOVERING) {
            ++g_recoveryCount;
            LOG(L"网络在恢复期内恢复，已取消本次关机。");
            ShowTrayTip(L"网络已恢复", L"已取消关机。", 1);
            g_state = ST_ONLINE;
        } else if (g_state == ST_SHUTTINGDOWN) {
            ++g_recoveryCount;
            CancelSystemShutdown();
            LOG(L"关机倒计时期间网络恢复，已执行 shutdown /a 取消关机。");
            ShowTrayTip(L"网络已恢复", L"已取消正在倒计时的关机。", 1);
            g_state = ST_ONLINE;
        }
        g_shutdownCmdSent = false;
        g_consecutiveFail = 0;
    } else {
        g_consecutiveFail++;
        if (g_state == ST_ONLINE) {
            wchar_t b[128];
            swprintf_s(b, 128, L"网络检测失败（%d/%d）", g_consecutiveFail, g_cfg.failThreshold);
            LOG(b);
            if (g_consecutiveFail >= g_cfg.failThreshold) {
                ++g_offlineCount;
                g_recoverSince = time(NULL);
                g_state = ST_RECOVERING;
                wchar_t b2[256];
                swprintf_s(b2, 256, L"连续 %d 次检测断网，进入恢复期（%d 分钟）。恢复期内改为每 2 秒 ping 检测，联网立即取消关机。",
                           g_consecutiveFail, g_cfg.recoveryMinutes);
                LOG(b2);
                wchar_t tip[160];
                swprintf_s(tip, 160, L"%d 分钟恢复期内每 2 秒检测，联网可自动取消关机。", g_cfg.recoveryMinutes);
                ShowTrayTip(L"网络断开", tip, 2);
            }
        } else if (g_state == ST_RECOVERING) {
            LOG(L"恢复期内检测：仍然断网。");
        } else if (g_state == ST_SHUTTINGDOWN) {
            LOG(L"关机倒计时内检测：仍然断网。");
        }
    }
    RefreshStatus();
}

static void TimerTick() {
    double interval = (g_state == ST_RECOVERING || g_state == ST_SHUTTINGDOWN)
        ? (std::min)(2.0, (double)g_cfg.interval) : (double)g_cfg.interval;
    time_t now = time(NULL);
    if (g_monitoring && !g_checking && difftime(now, g_lastCheck) >= interval) {
        g_lastCheck = now;
        DoCheck();
    }
    if (g_state == ST_RECOVERING && difftime(now, g_recoverSince) >= g_cfg.recoveryMinutes * 60) {
        IssueShutdownCountdown();
    }
    if (g_state == ST_SHUTTINGDOWN && now >= g_shutdownAt) {
        g_state = ST_DONE;
        g_monitoring = false;
        KillTimer(g_hwnd, 1);
        LOG(L"关机倒计时结束，等待系统关机。");
    }
    RefreshStatus();
}

// ---------------- 托盘 ----------------
static HICON MakeDotIcon(COLORREF c) {
    const int w = 16, h = 16;
    HDC dc = GetDC(NULL);
    BITMAPINFO bi; ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = h;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = NULL;
    HBITMAP hbm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, dc);
    if (!hbm) return NULL;
    BYTE* p = (BYTE*)bits;
    int R = GetRValue(c), G = GetGValue(c), B = GetBValue(c);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            double dx = x + 0.5 - 8, dy = y + 0.5 - 8;
            BYTE* q = p + ((h - 1 - y) * w + x) * 4;
            if (dx * dx + dy * dy <= 49) { q[0] = B; q[1] = G; q[2] = R; q[3] = 255; }
            else { q[0] = q[1] = q[2] = q[3] = 0; }
        }
    }
    HBITMAP mask = CreateBitmap(w, h, 1, 1, NULL);
    ICONINFO ii; ZeroMemory(&ii, sizeof(ii));
    ii.fIcon = TRUE; ii.hbmColor = hbm; ii.hbmMask = mask;
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(hbm); DeleteObject(mask);
    return icon;
}

static void InitTray() {
    g_iconApp = (HICON)LoadImageW(g_hInst, MAKEINTRESOURCE(IDI_APP), IMAGE_ICON, 64, 64, LR_DEFAULTCOLOR);
    if (!g_iconApp)
        g_iconApp = (HICON)LoadImageW(g_hInst, MAKEINTRESOURCE(IDI_APP), IMAGE_ICON, 0, 0, LR_DEFAULTCOLOR);
    g_iconOnline = MakeDotIcon(U::GREEN);
    g_iconWarn   = MakeDotIcon(U::ORANGE);
    g_iconDanger = MakeDotIcon(U::RED);
    g_iconPaused = MakeDotIcon(U::GRAY);
    ZeroMemory(&g_nid, sizeof(g_nid));
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon = g_iconApp ? g_iconApp : g_iconOnline;
    wcscpy_s(g_nid.szTip, 128, L"断网关机助手");
    g_trayAdded = (Shell_NotifyIconW(NIM_ADD, &g_nid) == TRUE);
}
static void RemoveTray() {
    if (g_trayAdded) { Shell_NotifyIconW(NIM_DELETE, &g_nid); g_trayAdded = false; }
}
static void ShowTrayTip(const wchar_t* title, const wchar_t* text, int flags) {
    if (!g_trayAdded) return;
    g_nid.uFlags |= NIF_INFO;
    wcscpy_s(g_nid.szInfoTitle, 64, title);
    wcscpy_s(g_nid.szInfo, 256, text);
    g_nid.dwInfoFlags = (flags == 2) ? NIIF_WARNING : NIIF_INFO;
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
    g_nid.uFlags &= ~NIF_INFO;
}
static void SetTrayIcon(HICON h, const wchar_t* tip) {
    if (!g_trayAdded) return;
    g_nid.uFlags = NIF_ICON | NIF_TIP;
    g_nid.hIcon = h;
    wcscpy_s(g_nid.szTip, 128, tip);
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

// ================= 绘制引擎 =================
static COLORREF MixColor(COLORREF a, COLORREF b, double t) {
    int r = (int)(GetRValue(a) * t + GetRValue(b) * (1 - t));
    int g = (int)(GetGValue(a) * t + GetGValue(b) * (1 - t));
    int bl= (int)(GetBValue(a) * t + GetBValue(b) * (1 - t));
    return RGB((BYTE)r, (BYTE)g, (BYTE)bl);
}
static void FillRectC(HDC dc, RECT rc, COLORREF c) {
    HBRUSH b = CreateSolidBrush(c);
    FillRect(dc, &rc, b);
    DeleteObject(b);
}
static void TextAt(HDC dc, const wchar_t* s, RECT rc, UINT fmt, COLORREF c, HFONT f) {
    HFONT of = (HFONT)SelectObject(dc, f);
    SetTextColor(dc, c);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, s, -1, &rc, fmt);
    SelectObject(dc, of);
}
static void FillCircle(HDC dc, int cx, int cy, int r, COLORREF c) {
    HBRUSH b = CreateSolidBrush(c);
    HBRUSH ob = (HBRUSH)SelectObject(dc, b);
    Ellipse(dc, cx - r, cy - r, cx + r, cy + r);
    SelectObject(dc, ob);
    DeleteObject(b);
}
// 圆角卡片 / 渐变按钮；border=CLR_INVALID 表示不描边
static void RoundBox(HDC dc, RECT rc, int rad, COLORREF fill, COLORREF border,
                     bool grad = false, COLORREF grad2 = 0) {
    HRGN rgn = CreateRoundRectRgn(rc.left, rc.top, rc.right + 1, rc.bottom + 1, rad, rad);
    int sv = SaveDC(dc);
    SelectClipRgn(dc, rgn);
    if (grad) {
        TRIVERTEX v[2] = {
            { rc.left,  rc.top,    (COLOR16)(GetRValue(fill)  << 8), (COLOR16)(GetGValue(fill)  << 8), (COLOR16)(GetBValue(fill)  << 8), 0 },
            { rc.right, rc.bottom, (COLOR16)(GetRValue(grad2) << 8), (COLOR16)(GetGValue(grad2) << 8), (COLOR16)(GetBValue(grad2) << 8), 0 }
        };
        GRADIENT_RECT gr = { 0, 1 };
        GradientFill(dc, v, 2, &gr, 1, GRADIENT_FILL_RECT_V);
    } else {
        FillRectC(dc, rc, fill);
    }
    if (border != CLR_INVALID) {
        HPEN p = CreatePen(PS_SOLID, 1, border);
        HPEN op = (HPEN)SelectObject(dc, p);
        HBRUSH ob = (HBRUSH)SelectObject(dc, (HBRUSH)GetStockObject(NULL_BRUSH));
        RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, rad, rad);
        SelectObject(dc, op);
        SelectObject(dc, ob);
        DeleteObject(p);
    }
    RestoreDC(dc, sv);
    DeleteObject(rgn);
}
static void DrawGlowDot(HDC dc, int cx, int cy, COLORREF c) {
    FillCircle(dc, cx, cy, 25, MixColor(c, U::CARD, 0.90));
    FillCircle(dc, cx, cy, 19, MixColor(c, U::CARD, 0.62));
    FillCircle(dc, cx, cy, 13, c);
    FillCircle(dc, cx - 3, cy - 3, 3, MixColor(c, RGB(255,255,255), 0.55)); // 高光
}
static void DrawProgress(HDC dc, RECT rc, double pct, COLORREF c) {
    RoundBox(dc, rc, 4, RGB(232, 238, 248), CLR_INVALID);
    if (pct < 0) return;
    if (pct > 1) pct = 1;
    int w = (int)((rc.right - rc.left) * pct);
    if (w >= 4) {
        RECT f = { rc.left, rc.top, rc.left + w, rc.bottom };
        RoundBox(dc, f, 4, c, CLR_INVALID);
    }
}
static void DrawHeader(HDC dc, const RECT& rc) {
    TRIVERTEX v[2] = {
        { rc.left, rc.top,    (COLOR16)(GetRValue(U::PRIMARY_D)<<8), (COLOR16)(GetGValue(U::PRIMARY_D)<<8), (COLOR16)(GetBValue(U::PRIMARY_D)<<8), 0 },
        { rc.right,rc.bottom, (COLOR16)(GetRValue(U::PRIMARY)<<8),   (COLOR16)(GetGValue(U::PRIMARY)<<8),   (COLOR16)(GetBValue(U::PRIMARY)<<8),   0 }
    };
    GRADIENT_RECT gr = { 0, 1 };
    GradientFill(dc, v, 2, &gr, 1, GRADIENT_FILL_RECT_H);
    if (g_iconApp) DrawIconEx(dc, 22, 17, g_iconApp, 44, 44, 0, NULL, DI_NORMAL);
    RECT t1 = { 78, 12, 460, 46 };
    RECT t2 = { 80, 44, 460, 68 };
    TextAt(dc, L"断网关机助手", t1, DT_LEFT | DT_VCENTER | DT_SINGLELINE, RGB(255,255,255), g_fontTitle);
    TextAt(dc, L"离线守护  ·  自动关机保护", t2, DT_LEFT | DT_VCENTER | DT_SINGLELINE, RGB(198,214,255), g_fontSmall);
    // 右上角状态徽章
    RECT b = { rc.right - 146, 25, rc.right - 22, 55 };
    RoundBox(dc, b, 15, RGB(74, 105, 205), CLR_INVALID);
    TextAt(dc, g_view.badge.c_str(), b, DT_CENTER | DT_VCENTER | DT_SINGLELINE, RGB(255,255,255), g_fontSmall);
}
static void DrawHero(HDC dc, const RECT& rc) {
    RoundBox(dc, rc, 12, U::CARD, U::BORDER);
    RECT bar = { rc.left, rc.top + 16, rc.left + 4, rc.bottom - 16 };
    FillRectC(dc, bar, g_view.color);
    DrawGlowDot(dc, rc.left + 54, (rc.top + rc.bottom) / 2, g_view.color);
    int tx = rc.left + 96;
    RECT r1 = { tx, rc.top + 15, rc.right - 26, rc.top + 46 };
    RECT r2 = { tx, rc.top + 46, rc.right - 26, rc.top + 72 };
    RECT r3 = { tx, rc.top + 78, rc.right - 26, rc.top + 87 };
    TextAt(dc, g_view.title.c_str(), r1, DT_LEFT | DT_VCENTER | DT_SINGLELINE, U::TEXT, g_fontBig);
    TextAt(dc, g_view.sub.c_str(),   r2, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, U::MUTED, g_font);
    DrawProgress(dc, r3, g_view.progress, g_view.color);
}
static void DrawCardTitle(HDC dc, const RECT& card, const wchar_t* title) {
    RECT bar = { card.left + 16, card.top + 16, card.left + 19, card.top + 33 };
    FillRectC(dc, bar, U::PRIMARY);
    RECT t = { card.left + 27, card.top + 12, card.right - 16, card.top + 37 };
    TextAt(dc, title, t, DT_LEFT | DT_VCENTER | DT_SINGLELINE, U::TEXT, g_fontBold);
}
static void DrawInputBox(HDC dc, RECT rc) {
    RoundBox(dc, rc, 6, RGB(250, 251, 254), U::INPUT_BD);
}

// ---------------- 状态视图 ----------------
static void ComputeStatusView() {
    g_view.color = U::GREEN;
    g_view.icon = g_iconOnline;
    g_view.progress = -1;
    time_t now = time(NULL);
    switch (g_state) {
    case ST_PAUSED:
        g_view.title = L"监控已暂停";
        g_view.sub = L"点击「继续监控」恢复断网守护";
        g_view.badge = L"已暂停";
        g_view.color = U::GRAY;
        g_view.icon = g_iconPaused;
        g_view.trayTip = L"断网关机助手 - 已暂停";
        break;
    case ST_ONLINE: {
        double el = g_lastCheck ? difftime(now, g_lastCheck) : 0;
        g_view.progress = g_cfg.interval > 0 ? el / g_cfg.interval : 0;
        wchar_t b[256];
        swprintf_s(b, 256, L"每 %d 秒检测一次 · 检测地址：%s", g_cfg.interval, g_cfg.targets.c_str());
        g_view.title = L"网络正常";
        g_view.sub = b;
        g_view.badge = L"守护中";
        g_view.color = U::GREEN;
        g_view.icon = g_iconOnline;
        g_view.trayTip = L"断网关机助手 - 网络正常";
        break;
    }
    case ST_RECOVERING: {
        double r = g_cfg.recoveryMinutes * 60 - difftime(now, g_recoverSince);
        std::wstring d = FormatDuration(r);
        g_view.progress = 1.0 - r / (g_cfg.recoveryMinutes * 60.0);
        wchar_t b[256];
        swprintf_s(b, 256, L"剩余 %s · 每 2 秒高频检测，联网立即取消关机", d.c_str());
        g_view.title = L"网络断开 · 恢复期";
        g_view.sub = b;
        g_view.badge = L"恢复期";
        g_view.color = U::ORANGE;
        g_view.icon = g_iconWarn;
        g_view.trayTip = L"断网关机助手 - 恢复期 " + d;
        break;
    }
    case ST_SHUTTINGDOWN: {
        double s = g_shutdownAt - now;
        long sec = (long)(s + 0.999); if (sec < 0) sec = 0;
        g_view.progress = g_cfg.countdownSec > 0 ? 1.0 - (double)sec / g_cfg.countdownSec : 1;
        wchar_t b[256];
        swprintf_s(b, 256, L"%ld 秒后关机 · 立即联网仍可取消", sec);
        g_view.title = L"即将关机 · 倒计时";
        g_view.sub = b;
        g_view.badge = L"倒计时";
        g_view.color = U::RED;
        g_view.icon = g_iconDanger;
        g_view.trayTip = L"断网关机助手 - " + std::to_wstring(sec) + L" 秒后关机";
        break;
    }
    case ST_DONE:
        g_view.progress = 1;
        g_view.title = L"关机命令已下达";
        g_view.sub = L"系统正在关机……";
        g_view.badge = L"已下达";
        g_view.color = U::RED;
        g_view.icon = g_iconDanger;
        g_view.trayTip = L"断网关机助手 - 正在关机";
        break;
    }
}

static void RefreshStatus() {
    if (!g_hwnd || !IsWindow(g_hwnd)) return;
    ComputeStatusView();
    // 性能：托盘 IPC 与按钮文本只在内容变化时更新，避免每秒无效系统调用
    static std::wstring lastTip;
    static HICON lastIcon = NULL;
    if (lastIcon != g_view.icon || lastTip != g_view.trayTip) {
        SetTrayIcon(g_view.icon, g_view.trayTip.c_str());
        lastIcon = g_view.icon;
        lastTip = g_view.trayTip;
    }
    static bool lastMonitoring = true;
    if (g_hToggle && lastMonitoring != g_monitoring) {
        SetWindowTextW(g_hToggle, g_monitoring ? L"暂停监控" : L"继续监控");
        InvalidateRect(g_hToggle, NULL, TRUE);
        lastMonitoring = g_monitoring;
    }
    static std::wstring lastBadge;
    if (lastBadge != g_view.badge) {
        RECT rh = { 0, 0, CW, HDR_H };
        InvalidateRect(g_hwnd, &rh, FALSE);  // 徽章在 header，仅在变化时重绘
        lastBadge = g_view.badge;
    }
    // 仅重绘状态相关区域（进度条每秒变化），避免整窗失效导致子控件闪烁
    InvalidateRect(g_hwnd, &R_HERO, FALSE);
}

// ---------------- 控件创建 ----------------
static HWND AddEdit(HWND parent, const wchar_t* text, int x, int y, int w, int h, int id) {
    HWND c = CreateWindowExW(0, L"Edit", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                             x + 1, y + 1, w - 2, h - 2, parent, (HMENU)(INT_PTR)id, g_hInst, NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_font, TRUE);
    return c;
}
static HWND AddOwnerBtn(HWND parent, const wchar_t* text, int x, int y, int w, int h, int id) {
    HWND c = CreateWindowExW(0, L"Button", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                             x, y, w, h, parent, (HMENU)(INT_PTR)id, g_hInst, NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_fontBold, TRUE);
    SubclassButton(c);
    return c;
}
static HWND AddOwnerCheck(HWND parent, const wchar_t* text, int x, int y, int w, int h, int id) {
    HWND c = CreateWindowExW(0, L"Button", text,
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX | BS_OWNERDRAW,
                             x, y, w, h, parent, (HMENU)(INT_PTR)id, g_hInst, NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_font, TRUE);
    return c;
}
static void SetIntEdit(HWND h, int v) { SetWindowTextW(h, std::to_wstring(v).c_str()); }
static int GetIntEdit(HWND h) { wchar_t b[32]; GetWindowTextW(h, b, 32); return _wtoi(b); }

static void LoadConfigToUi() {
    SetWindowTextW(g_hTargets, g_cfg.targets.c_str());
    SetIntEdit(g_hInterval, g_cfg.interval);
    SetIntEdit(g_hRecover, g_cfg.recoveryMinutes);
    SetIntEdit(g_hCountdown, g_cfg.countdownSec);
    SendMessageW(g_hForce, BM_SETCHECK, g_cfg.force ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_hAutoStart, BM_SETCHECK, g_cfg.autoStart ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_hStartMin, BM_SETCHECK, g_cfg.startMin ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_hDryRun, BM_SETCHECK, g_cfg.dryRun ? BST_CHECKED : BST_UNCHECKED, 0);
}

static void ApplyAutoStart() {
    HKEY hk = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hk) != ERROR_SUCCESS)
        return;
    if (g_cfg.autoStart) {
        wchar_t exe[MAX_PATH]; GetModuleFileNameW(NULL, exe, MAX_PATH);
        std::wstring cmd = L"\"" + std::wstring(exe) + L"\"";
        RegSetValueExW(hk, L"NetOffGuard", 0, REG_SZ, (const BYTE*)cmd.c_str(), (DWORD)((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(hk, L"NetOffGuard");
    }
    RegCloseKey(hk);
}

// ---------------- 自绘按钮 / 复选框 / 日志项 ----------------
static void DrawOwnerButton(DRAWITEMSTRUCT* di) {
    HDC dc = di->hDC;
    RECT rc = di->rcItem;
    wchar_t txt[64] = {0};
    GetWindowTextW(di->hwndItem, txt, 64);
    int id = GetDlgCtrlID(di->hwndItem);
    bool primary = (id == IDC_APPLY || id == IDC_TOGGLE || id == IDABOUT_OK);

    POINT pt; GetCursorPos(&pt); MapWindowPoints(NULL, di->hwndItem, &pt, 1);
    bool hover = (PtInRect(&rc, pt) != FALSE) && !(di->itemState & ODS_DISABLED);
    bool pressed = (di->itemState & ODS_SELECTED) != 0;

    COLORREF fill, border, text;
    if (primary) {
        fill   = pressed ? U::PRIMARY_D : (hover ? U::PRIMARY_L : U::PRIMARY);
        border = fill;
        text   = RGB(255,255,255);
    } else {
        fill   = pressed ? RGB(226,235,255) : (hover ? RGB(239,244,255) : U::CARD);
        border = hover ? U::PRIMARY : U::INPUT_BD;
        text   = hover ? U::PRIMARY : U::TEXT;
    }
    if (di->itemState & ODS_DISABLED) {
        fill = RGB(236,240,247); border = U::BORDER; text = U::GRAY;
    }
    RoundBox(dc, rc, 7, fill, border, primary && !pressed, U::PRIMARY_L);
    TextAt(dc, txt, rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE, text, g_fontBold);
    if (di->itemState & ODS_FOCUS) {
        RECT fr = { rc.left + 3, rc.top + 3, rc.right - 3, rc.bottom - 3 };
        DrawFocusRect(dc, &fr);
    }
}
static void DrawOwnerCheck(DRAWITEMSTRUCT* di) {
    HDC dc = di->hDC;
    RECT rc = di->rcItem;
    FillRectC(dc, rc, U::CARD);
    int cy = (rc.top + rc.bottom) / 2;
    RECT br = { rc.left, cy - 8, rc.left + 16, cy + 8 };
    bool checked = (di->itemState & ODS_CHECKED) != 0;
    RoundBox(dc, br, 3, checked ? U::PRIMARY : U::CARD,
             checked ? U::PRIMARY : U::INPUT_BD);
    if (checked) {
        HPEN p = CreatePen(PS_SOLID, 2, RGB(255,255,255));
        HPEN op = (HPEN)SelectObject(dc, p);
        MoveToEx(dc, rc.left + 4, cy, NULL);
        LineTo(dc, rc.left + 7, cy + 3);
        LineTo(dc, rc.left + 12, cy - 3);
        SelectObject(dc, op);
        DeleteObject(p);
    }
    wchar_t txt[256] = {0};
    GetWindowTextW(di->hwndItem, txt, 256);
    RECT tr = { rc.left + 24, rc.top, rc.right, rc.bottom };
    TextAt(dc, txt, tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE, U::TEXT, g_font);
    if (di->itemState & ODS_FOCUS) {
        RECT fr = { tr.left - 2, rc.top + 2, rc.right - 2, rc.bottom - 2 };
        DrawFocusRect(dc, &fr);
    }
}
static void DrawLogItem(DRAWITEMSTRUCT* di) {
    HDC dc = di->hDC;
    RECT rc = di->rcItem;
    bool sel = (di->itemState & ODS_SELECTED) != 0;
    FillRectC(dc, rc, sel ? RGB(229,238,255) : U::CARD);
    wchar_t buf[1200] = {0};
    SendMessageW(di->hwndItem, LB_GETTEXT, di->itemID, (LPARAM)buf);
    std::wstring s = buf;
    COLORREF dot = U::MUTED;
    if (s.find(L"关机") != std::wstring::npos || s.find(L"倒计时") != std::wstring::npos) dot = U::RED;
    else if (s.find(L"恢复期") != std::wstring::npos || s.find(L"断网") != std::wstring::npos || s.find(L"失败") != std::wstring::npos) dot = U::ORANGE;
    else if (s.find(L"恢复") != std::wstring::npos || s.find(L"取消") != std::wstring::npos) dot = U::GREEN;
    FillCircle(dc, rc.left + 13, (rc.top + rc.bottom) / 2, 3, dot);
    int tx = rc.left + 26;
    size_t e = s.find(L']');
    if (!s.empty() && s[0] == L'[' && e != std::wstring::npos) {
        std::wstring t = s.substr(0, e + 1);
        std::wstring m = s.substr(e + 1);
        RECT rt = { tx, rc.top, tx + 72, rc.bottom };
        TextAt(dc, t.c_str(), rt, DT_LEFT | DT_VCENTER | DT_SINGLELINE, U::MUTED, g_fontSmall);
        tx += 76;
        RECT rm = { tx, rc.top, rc.right - 8, rc.bottom };
        TextAt(dc, m.c_str(), rm, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, U::TEXT, g_font);
    } else {
        RECT rm = { tx, rc.top, rc.right - 8, rc.bottom };
        TextAt(dc, buf, rm, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, U::TEXT, g_font);
    }
}

// 按钮 hover 重绘：子类化 Button，捕获进入/离开
static LRESULT CALLBACK BtnProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_MOUSEMOVE) {
        if (g_trackBtn != h) {
            TRACKMOUSEEVENT tme;
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = h;
            tme.dwHoverTime = 0;
            TrackMouseEvent(&tme);
            g_trackBtn = h;
        }
        InvalidateRect(h, NULL, FALSE);
    } else if (m == WM_MOUSELEAVE) {
        if (g_trackBtn == h) g_trackBtn = NULL;
        InvalidateRect(h, NULL, FALSE);
    }
    WNDPROC orig = (WNDPROC)GetWindowLongPtrW(h, GWLP_USERDATA);
    return orig ? CallWindowProc(orig, h, m, w, l) : DefWindowProcW(h, m, w, l);
}
// 对单个按钮做 subclass，原始过程存在该按钮自己的 USERDATA 中
static void SubclassButton(HWND c) {
    WNDPROC orig = (WNDPROC)SetWindowLongPtrW(c, GWLP_WNDPROC, (LONG_PTR)BtnProc);
    SetWindowLongPtrW(c, GWLP_USERDATA, (LONG_PTR)orig);
}

// ---------------- 关于窗口 ----------------
static bool RenderJpegFromResource(HDC hdc, int x, int y, int cx, int cy) {
    HRSRC hr = FindResourceW(g_hInst, MAKEINTRESOURCE(IDR_QRCODE), MAKEINTRESOURCE(10));
    if (!hr) return false;
    HGLOBAL hg = LoadResource(g_hInst, hr);
    if (!hg) return false;
    void* p = LockResource(hg);
    DWORD sz = SizeofResource(g_hInst, hr);
    if (!p || sz == 0) return false;
    IStream* stream = NULL;
    if (CreateStreamOnHGlobal(NULL, TRUE, &stream) != S_OK) return false;
    ULONG written = 0;
    stream->Write(p, sz, &written);
    LARGE_INTEGER zero; zero.QuadPart = 0;
    stream->Seek(zero, STREAM_SEEK_SET, NULL);
    IPicture* pic = NULL;
    HRESULT hr2 = OleLoadPicture(stream, 0, FALSE, IID_IPicture, (void**)&pic);
    stream->Release();
    if (FAILED(hr2) || !pic) return false;
    long w = 0, hh = 0;
    pic->get_Width(&w); pic->get_Height(&hh);
    HRESULT rr = pic->Render(hdc, x, y, cx, cy, 0, hh, w, -hh, NULL);
    pic->Release();
    return SUCCEEDED(rr);
}

static LRESULT CALLBACK AboutWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        RECT rc; GetClientRect(h, &rc);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
        HBITMAP ob = (HBITMAP)SelectObject(mem, bmp);

        FillRectC(mem, rc, U::BG);
        RECT hdr = { 0, 0, rc.right, 74 };
        TRIVERTEX v[2] = {
            { 0, 0, (COLOR16)(GetRValue(U::PRIMARY_D)<<8), (COLOR16)(GetGValue(U::PRIMARY_D)<<8), (COLOR16)(GetBValue(U::PRIMARY_D)<<8), 0 },
            { rc.right, 74, (COLOR16)(GetRValue(U::PRIMARY)<<8), (COLOR16)(GetGValue(U::PRIMARY)<<8), (COLOR16)(GetBValue(U::PRIMARY)<<8), 0 }
        };
        GRADIENT_RECT gr = { 0, 1 };
        GradientFill(mem, v, 2, &gr, 1, GRADIENT_FILL_RECT_H);
        TextAt(mem, L"关于", { 24, 18, 200, 54 }, DT_LEFT | DT_VCENTER | DT_SINGLELINE, RGB(255,255,255), g_fontTitle);
        TextAt(mem, L"断网关机助手", { 24, 46, 260, 68 }, DT_LEFT | DT_VCENTER | DT_SINGLELINE, RGB(198,214,255), g_fontSmall);

        // 主体白卡
        RECT card = { 18, 88, rc.right - 18, rc.bottom - 64 };
        RoundBox(mem, card, 12, U::CARD, U::BORDER);
        if (g_iconApp) DrawIconEx(mem, (rc.right - 64) / 2, 104, g_iconApp, 64, 64, 0, NULL, DI_NORMAL);
        RECT t1 = { 20, 172, rc.right - 20, 200 };
        RECT t2 = { 20, 200, rc.right - 20, 220 };
        RECT t3 = { 20, 224, rc.right - 20, 248 };
        TextAt(mem, L"断网关机助手", t1, DT_CENTER | DT_VCENTER | DT_SINGLELINE, U::TEXT, g_fontTitle);
        TextAt(mem, L"版本 1.1.0  ·  原生单文件版", t2, DT_CENTER | DT_VCENTER | DT_SINGLELINE, U::MUTED, g_fontSmall);
        TextAt(mem, L"作者：逆流画面（利嘉眼睛哥）", t3, DT_CENTER | DT_VCENTER | DT_SINGLELINE, U::TEXT, g_fontBold);

        // 二维码白卡
        int qx = (rc.right - 168) / 2;
        RoundBox(mem, { qx - 6, 256, qx + 174, 426 }, 10, RGB(250,251,254), U::INPUT_BD);
        RenderJpegFromResource(mem, qx, 262, 162, 162);
        TextAt(mem, L"扫码关注公众号", { 20, 430, rc.right - 20, 452 },
               DT_CENTER | DT_VCENTER | DT_SINGLELINE, U::MUTED, g_fontSmall);

        // 应用场景（核心价值定位）
        RECT sceneBox = { 32, 458, rc.right - 32, 566 };
        RoundBox(mem, sceneBox, 8, RGB(236,242,255), RGB(205,218,250));
        TextAt(mem, L"应用场景", { 42, 464, rc.right - 42, 486 },
               DT_LEFT | DT_VCENTER | DT_SINGLELINE, U::PRIMARY, g_fontBold);
        const wchar_t* scene =
            L"专为配备 UPS 的服务器设计。入门级 UPS 在市电中断时往往没有状态回传信号，\n"
            L"也无法自动保护服务器。本软件通过持续探测网关、外网或指定目标设备的连通性\n"
            L"来判定市电状态；一旦确认市电中断，将在设定的恢复期后自动关闭服务器，\n"
            L"避免 UPS 电量耗尽导致意外断电和数据损坏。";
        TextAt(mem, scene, { 42, 488, rc.right - 42, 562 }, DT_LEFT | DT_TOP, U::TEXT, g_fontSmall);

        // 功能描述
        RECT descBox = { 32, 574, rc.right - 32, 654 };
        RoundBox(mem, descBox, 8, RGB(244,247,253), CLR_INVALID);
        const wchar_t* desc =
            L"连续 2 次断网进入恢复期，每 2 秒高频检测，联网即取消；\n"
            L"恢复期结束仍未联网则下达关机命令，倒计时内联网仍可取消。\n"
            L"支持演练模式、运行统计、托盘常驻、开机自启与日志持久化。";
        TextAt(mem, desc, { 42, 580, rc.right - 42, 650 }, DT_LEFT | DT_TOP, U::TEXT, g_fontSmall);

        BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, ob);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_DRAWITEM: {
        DRAWITEMSTRUCT* di = (DRAWITEMSTRUCT*)l;
        if (di->CtlID == IDABOUT_OK) DrawOwnerButton(di);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(w) == IDABOUT_OK) { DestroyWindow(h); return 0; }
        break;
    case WM_CLOSE:
        DestroyWindow(h); return 0;
    case WM_DESTROY:
        if (g_hAboutDlg == h) g_hAboutDlg = NULL;
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static void ShowAbout() {
    if (g_hAboutDlg && IsWindow(g_hAboutDlg)) { SetForegroundWindow(g_hAboutDlg); return; }
    static bool registered = false;
    if (!registered) {
        WNDCLASSW wc; ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc = AboutWndProc;
        wc.hInstance = g_hInst;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)GetStockObject(NULL_BRUSH);
        wc.lpszClassName = L"NetOffGuardAbout";
        if (!RegisterClassW(&wc)) return;
        registered = true;
    }
    int w = 540, h = 730;              // 客户区尺寸（绘制坐标按此布局）
    int ew = w + 8, eh = h + 42;       // 外框尺寸 = 客户区 + 边框/标题栏
    RECT pr; GetWindowRect(g_hwnd, &pr);
    int x = pr.left + (pr.right - pr.left - ew) / 2;
    int y = pr.top + (pr.bottom - pr.top - eh) / 2;
    if (x < 0) x = 0; if (y < 0) y = 0;
    g_hAboutDlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"NetOffGuardAbout", L"关于",
                               WS_POPUP | WS_CAPTION | WS_SYSMENU,
                               x, y, ew, eh, g_hwnd, NULL, g_hInst, NULL);
    if (!g_hAboutDlg) return;
    if (g_iconApp) SendMessageW(g_hAboutDlg, WM_SETICON, ICON_SMALL, (LPARAM)g_iconApp);
    g_hAboutOk = CreateWindowExW(0, L"Button", L"确 定",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON | BS_OWNERDRAW,
                                 (w - 110) / 2, h - 54, 110, 36,
                                 g_hAboutDlg, (HMENU)(INT_PTR)IDABOUT_OK, g_hInst, NULL);
    SendMessageW(g_hAboutOk, WM_SETFONT, (WPARAM)g_fontBold, TRUE);
    SubclassButton(g_hAboutOk);
    ShowWindow(g_hAboutDlg, SW_SHOW);
    EnableWindow(g_hwnd, FALSE);
    SetForegroundWindow(g_hAboutDlg);
    MSG msg;
    while (g_hAboutDlg && IsWindow(g_hAboutDlg) && GetMessageW(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    g_hAboutDlg = NULL;
    EnableWindow(g_hwnd, TRUE);
    SetForegroundWindow(g_hwnd);
}

// ---------------- 主窗口过程 ----------------
static void ToggleWindow() {
    if (IsWindowVisible(g_hwnd)) ShowWindow(g_hwnd, SW_HIDE);
    else { ShowWindow(g_hwnd, SW_SHOW); SetForegroundWindow(g_hwnd); }
}

static void OnApply() {
    bool wasRecovering = (g_state == ST_RECOVERING);
    wchar_t b[512]; GetWindowTextW(g_hTargets, b, 512);
    std::wstring targets = b;
    size_t a = targets.find_first_not_of(L" \t"), z = targets.find_last_not_of(L" \t");
    targets = (a == std::wstring::npos) ? L"" : targets.substr(a, z - a + 1);
    if (targets.empty()) { MessageBoxW(g_hwnd, L"请填写检测地址。", L"提示", MB_OK | MB_ICONWARNING); return; }
    // 校验每个目标地址格式，非法则拒绝保存，避免误配导致误关机
    std::vector<std::wstring> tlist = SplitTargets(targets);
    for (const std::wstring& t : tlist) {
        if (!IsValidTarget(t)) {
            MessageBoxW(g_hwnd, (L"检测地址含非法字符，请检查：\n" + t).c_str(), L"提示", MB_OK | MB_ICONWARNING);
            return;
        }
    }
    g_cfg.targets = targets;
    g_cfg.interval = ClampInt(GetIntEdit(g_hInterval), 5, 3600);
    g_cfg.recoveryMinutes = ClampInt(GetIntEdit(g_hRecover), 3, 1440);
    g_cfg.countdownSec = ClampInt(GetIntEdit(g_hCountdown), 0, 600);
    g_cfg.force = (SendMessageW(g_hForce, BM_GETCHECK, 0, 0) == BST_CHECKED);
    g_cfg.autoStart = (SendMessageW(g_hAutoStart, BM_GETCHECK, 0, 0) == BST_CHECKED);
    g_cfg.startMin = (SendMessageW(g_hStartMin, BM_GETCHECK, 0, 0) == BST_CHECKED);
    g_cfg.dryRun = (SendMessageW(g_hDryRun, BM_GETCHECK, 0, 0) == BST_CHECKED);
    if (g_cfg.recoveryMinutes < 3) { MessageBoxW(g_hwnd, L"断网关机时长最少 3 分钟。", L"提示", MB_OK | MB_ICONWARNING); return; }
    SaveConfig();
    ApplyAutoStart();
    LoadConfigToUi();
    if (wasRecovering) { g_recoverSince = time(NULL); LOG(L"设置已保存，恢复期按新时长重新开始。"); }
    else LOG(L"设置已保存。");
    RefreshStatus();
}

static void OnToggle() {
    if (g_monitoring) {
        if (g_state == ST_SHUTTINGDOWN) CancelSystemShutdown();
        g_monitoring = false; g_consecutiveFail = 0;
        if (g_state == ST_RECOVERING || g_state == ST_SHUTTINGDOWN) LOG(L"手动暂停监控，已取消本次关机。");
        g_state = ST_PAUSED;
        LOG(L"监控已暂停。");
    } else {
        g_monitoring = true; g_shutdownCmdSent = false; g_consecutiveFail = 0;
        g_state = ST_ONLINE; g_lastCheck = 0;
        LOG(L"监控已继续。");
        DoCheck();
    }
    RefreshStatus();
}

static void PaintMain(HDC dc) {
    RECT rc; GetClientRect(g_hwnd, &rc);
    FillRectC(dc, rc, U::BG);
    RECT hdr = { 0, 0, rc.right, HDR_H };
    DrawHeader(dc, hdr);
    DrawHero(dc, R_HERO);

    RoundBox(dc, R_SET, 12, U::CARD, U::BORDER);
    RoundBox(dc, R_LOG, 12, U::CARD, U::BORDER);
    DrawCardTitle(dc, R_SET, L"参数设置");
    DrawCardTitle(dc, R_LOG, L"运行日志");

    // 输入控件的外框（Edit 创建时内缩 1px，露出描边）
    DrawInputBox(dc, { 38, 270, 338, 299 });
    DrawInputBox(dc, { 38, 326, 134, 355 });
    DrawInputBox(dc, { 38, 382, 134, 411 });
    DrawInputBox(dc, { 38, 438, 134, 467 });

    // 标签与单位
    const wchar_t* lb = L"检测地址（IP 或域名，逗号分隔，任一通即联网）";
    TextAt(dc, lb, { 38, 248, 418, 268 }, DT_LEFT | DT_VCENTER | DT_SINGLELINE, U::MUTED, g_fontSmall);
    TextAt(dc, L"检测间隔", { 38, 304, 140, 324 }, DT_LEFT | DT_VCENTER | DT_SINGLELINE, U::TEXT, g_font);
    TextAt(dc, L"秒", { 140, 326, 176, 355 }, DT_LEFT | DT_VCENTER | DT_SINGLELINE, U::MUTED, g_font);
    TextAt(dc, L"断网恢复期（分钟，最少 3）", { 38, 360, 340, 380 }, DT_LEFT | DT_VCENTER | DT_SINGLELINE, U::TEXT, g_font);
    TextAt(dc, L"关机倒计时", { 38, 416, 140, 436 }, DT_LEFT | DT_VCENTER | DT_SINGLELINE, U::TEXT, g_font);
    TextAt(dc, L"秒", { 140, 438, 176, 467 }, DT_LEFT | DT_VCENTER | DT_SINGLELINE, U::MUTED, g_font);

    // 底部统计条：累计检测 / 断网 / 恢复 / 运行时长 + 演练模式提示
    wchar_t stats[256];
    std::wstring uptime = FormatDuration(g_startTime ? difftime(time(NULL), g_startTime) : 0);
    swprintf_s(stats, 256, L"本次运行：检测 %d 次  ·  断网 %d 次  ·  恢复 %d 次  ·  已运行 %s",
               g_checkCount, g_offlineCount, g_recoveryCount, uptime.c_str());
    if (g_cfg.dryRun) wcscat_s(stats, 256, L"      ·      [演练模式·不会真关机]");
    RECT foot = { 20, 612, 860, 634 };
    TextAt(dc, stats, foot, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS,
           g_cfg.dryRun ? U::ORANGE : U::MUTED, g_fontSmall);
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: {
        g_hwnd = h;
        // 字体：统一微软雅黑，正文/加粗/小字/大字/标题
        g_font      = CreateFontW(-13, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei");
        g_fontBold  = CreateFontW(-13, 0, 0, 0, FW_BOLD,   0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei");
        g_fontSmall = CreateFontW(-11, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei");
        g_fontBig   = CreateFontW(-21, 0, 0, 0, FW_BOLD,   0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei");
        g_fontTitle = CreateFontW(-21, 0, 0, 0, FW_BOLD,   0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei");

        // 输入区
        g_hTargets   = AddEdit(h, L"", 38, 270, 300, 29, IDC_TARGETS);
        g_hUseGw     = AddOwnerBtn(h, L"用网关", 346, 270, 82, 29, IDC_USEGW);
        g_hInterval  = AddEdit(h, L"60", 38, 326, 96, 29, IDC_INTERVAL);
        g_hRecover   = AddEdit(h, L"5",  38, 382, 96, 29, IDC_RECOVER);
        g_hCountdown = AddEdit(h, L"30", 38, 438, 96, 29, IDC_COUNTDOWN);

        // 选项（两行）
        g_hForce    = AddOwnerCheck(h, L"强制关闭程序 /f", 38, 474, 180, 24, IDC_FORCE);
        g_hDryRun   = AddOwnerCheck(h, L"演练模式（不真关机）", 226, 474, 194, 24, IDC_DRYRUN);
        g_hAutoStart= AddOwnerCheck(h, L"开机自动运行", 38, 502, 150, 24, IDC_AUTOSTART);
        g_hStartMin = AddOwnerCheck(h, L"启动时最小化到托盘", 196, 502, 210, 24, IDC_STARTMIN);

        // 操作按钮
        // 四个操作按钮，一行等宽排布（可用宽度 38~420 = 382）
        g_hApply    = AddOwnerBtn(h, L"保存设置", 38,  540, 88, 34, IDC_APPLY);
        g_hToggle   = AddOwnerBtn(h, L"暂停监控", 134, 540, 88, 34, IDC_TOGGLE);
        g_hCheckNow = AddOwnerBtn(h, L"立即检测", 230, 540, 88, 34, IDC_CHECKNOW);
        g_hAbout    = AddOwnerBtn(h, L"关于",     326, 540, 88, 34, IDC_ABOUT);

        // 日志列表（自绘，彩色圆点 + 时间前缀）
        g_hLog = CreateWindowExW(0, L"ListBox", L"",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL |
                                 LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS,
                                 464, 250, 384, 344, h, (HMENU)(INT_PTR)IDC_LOG, g_hInst, NULL);
        SendMessageW(g_hLog, WM_SETFONT, (WPARAM)g_font, TRUE);
        SendMessageW(g_hLog, LB_SETITEMHEIGHT, 0, 24);
        // 日志区右上角"清空"按钮
        g_hClearLog = AddOwnerBtn(h, L"清空", 780, 220, 62, 24, IDC_CLEARLOG);

        InitTray();
        LoadConfigToUi();
        ApplyAutoStart();
        SetTimer(h, 1, 1000, NULL);
        PostMessageW(h, WM_FIRSTCHECK, 0, 0);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        RECT rc; GetClientRect(h, &rc);
        if (!g_memDC) {
            g_memDC = CreateCompatibleDC(dc);
            g_memBmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
        }
        HBITMAP ob = (HBITMAP)SelectObject(g_memDC, g_memBmp);
        PaintMain(g_memDC);
        BitBlt(dc, 0, 0, rc.right, rc.bottom, g_memDC, 0, 0, SRCCOPY);
        SelectObject(g_memDC, ob);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_CTLCOLOREDIT: {
        SetTextColor((HDC)w, U::TEXT);
        SetBkColor((HDC)w, RGB(250,251,254));
        return (LRESULT)GetStockObject(WHITE_BRUSH);
    }
    case WM_CTLCOLORLISTBOX: {
        SetTextColor((HDC)w, U::TEXT);
        SetBkColor((HDC)w, U::CARD);
        return (LRESULT)GetStockObject(WHITE_BRUSH);
    }
    case WM_DRAWITEM: {
        DRAWITEMSTRUCT* di = (DRAWITEMSTRUCT*)l;
        if (di->CtlID == IDC_LOG) { DrawLogItem(di); return TRUE; }
        int id = GetDlgCtrlID(di->hwndItem);
        if (id == IDC_FORCE || id == IDC_AUTOSTART || id == IDC_STARTMIN || id == IDC_DRYRUN) { DrawOwnerCheck(di); return TRUE; }
        if (id == IDC_APPLY || id == IDC_TOGGLE || id == IDC_CHECKNOW ||
            id == IDC_ABOUT || id == IDC_USEGW || id == IDC_CLEARLOG) { DrawOwnerButton(di); return TRUE; }
        return 0;
    }
    case WM_FIRSTCHECK:
        LOG(L"开始首次网络检测……");
        DoCheck();
        return 0;
    case WM_CHECKDONE:
        g_checking = false;
        ++g_checkCount;
        ApplyCheckResult(w != 0);
        return 0;
    case WM_TIMER:
        TimerTick();
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(w);
        switch (id) {
        case IDC_APPLY: OnApply(); break;
        case IDC_TOGGLE:
        case IDM_TOGGLE: OnToggle(); break;
        case IDC_CHECKNOW:
            g_lastCheck = time(NULL); LOG(L"手动检测中……"); DoCheck(); break;
        case IDC_ABOUT: ShowAbout(); break;
        case IDC_CLEARLOG:
        case IDM_CLEARLOG:
            SendMessageW(g_hLog, LB_RESETCONTENT, 0, 0);
            LOG(L"日志已清空（磁盘记录保留）。");
            break;
        case IDM_TESTSHUTDOWN:
            RunShutdown(L"/s /t 60");
            LOG(L"手动触发关机演练（60 秒后关机，可 shutdown /a 取消）。");
            ShowTrayTip(L"关机演练", L"已下发 60 秒关机命令，可取消。", 2);
            break;
        case IDC_USEGW: {
            std::wstring gw = GetDefaultGateway();
            if (gw.empty()) MessageBoxW(h, L"没有检测到默认网关，请手动填写检测地址。", L"提示", MB_OK | MB_ICONWARNING);
            else { SetWindowTextW(g_hTargets, gw.c_str()); wchar_t b[128]; swprintf_s(b, 128, L"已填入网关地址：%s", gw.c_str()); LOG(b); }
            break;
        }
        case IDM_SHOW: ToggleWindow(); break;
        case IDM_EXIT:
            if (g_state == ST_SHUTTINGDOWN) CancelSystemShutdown();
            g_exitRequested = true; LOG(L"用户退出程序。");
            DestroyWindow(h); break;
        }
        return 0;
    }
    case WM_TRAYICON: {
        UINT ev = LOWORD(l);
        if (ev == WM_LBUTTONDBLCLK || ev == WM_LBUTTONUP) ToggleWindow();
        else if (ev == WM_RBUTTONUP) {
            POINT pt; GetCursorPos(&pt);
            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, IDM_SHOW, L"显示 / 隐藏窗口");
            AppendMenuW(menu, MF_STRING, IDM_TOGGLE, L"暂停 / 继续监控");
            AppendMenuW(menu, MF_STRING, IDC_CHECKNOW, L"立即检测");
            AppendMenuW(menu, MF_STRING, IDM_CLEARLOG, L"清空日志");
            AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
            AppendMenuW(menu, MF_STRING, IDM_TESTSHUTDOWN, L"关机演练（60 秒）");
            AppendMenuW(menu, MF_STRING, IDM_EXIT, L"退出");
            SetForegroundWindow(h);
            TrackPopupMenu(menu, TPM_RIGHTALIGN | TPM_BOTTOMALIGN, pt.x, pt.y, 0, h, NULL);
            PostMessageW(h, WM_NULL, 0, 0);
            DestroyMenu(menu);
        }
        return 0;
    }
    case WM_CLOSE:
        if (!g_exitRequested) {
            ShowWindow(h, SW_HIDE);
            if (!g_tipShown) { g_tipShown = true; ShowTrayTip(L"断网关机助手", L"程序已隐藏到托盘，仍在后台监控。右键托盘图标可退出。", 1); }
            return 0;
        }
        DestroyWindow(h); return 0;
    case WM_DESTROY:
        KillTimer(h, 1);
        RemoveTray();
        if (g_memBmp) { DeleteObject(g_memBmp); g_memBmp = NULL; }
        if (g_memDC) { DeleteDC(g_memDC); g_memDC = NULL; }
        if (g_font) DeleteObject(g_font);
        if (g_fontBold) DeleteObject(g_fontBold);
        if (g_fontSmall) DeleteObject(g_fontSmall);
        if (g_fontBig) DeleteObject(g_fontBig);
        if (g_fontTitle) DeleteObject(g_fontTitle);
        if (g_iconApp) DestroyIcon(g_iconApp);
        if (g_iconOnline) DestroyIcon(g_iconOnline);
        if (g_iconWarn) DestroyIcon(g_iconWarn);
        if (g_iconDanger) DestroyIcon(g_iconDanger);
        if (g_iconPaused) DestroyIcon(g_iconPaused);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

// ---------------- 单实例 ----------------
static void BringExistingToFront() {
    HWND hOld = FindWindowW(L"NetOffGuardNative", NULL);
    if (!hOld || !IsWindow(hOld)) return;
    if (IsIconic(hOld)) ShowWindow(hOld, SW_RESTORE);
    else ShowWindow(hOld, SW_SHOW);
    SetForegroundWindow(hOld);
    FlashWindow(hOld, TRUE);
}

// ---------------- 入口 ----------------
int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow) {
    g_hInst = hInst;
    HANDLE hMutex = CreateMutexW(NULL, TRUE, L"NetOffGuard_SingleInstance_Mutex_7f3a2c1d");
    if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        BringExistingToFront();
        CloseHandle(hMutex);
        return 0;
    }

    InitCommonControls();
    OleInitialize(NULL);
    WSADATA wsa; WSAStartup(MAKEWORD(2, 2), &wsa);

    g_startTime = time(NULL);
    InitPaths();
    LoadConfig();
    if (g_cfg.targets.empty()) {
        std::wstring gw = GetDefaultGateway();
        g_cfg.targets = gw.empty() ? L"223.5.5.5" : gw;
    }

    WNDCLASSW wc; ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(NULL_BRUSH);
    wc.lpszClassName = L"NetOffGuardNative";
    if (!RegisterClassW(&wc)) return 1;

    // 外框尺寸 = 客户区 880x640 + 标题栏/边框（约 16x40）
    int sw = g_cfg.startMin ? SW_HIDE : nCmdShow;
    g_hwnd = CreateWindowExW(0, L"NetOffGuardNative", L"断网关机助手",
                             WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX & ~WS_THICKFRAME,
                             CW_USEDEFAULT, CW_USEDEFAULT, CW + 16, CH + 40,
                             NULL, NULL, hInst, NULL);
    if (!g_hwnd) return 1;
    if (g_iconApp) { SendMessageW(g_hwnd, WM_SETICON, ICON_BIG, (LPARAM)g_iconApp); SendMessageW(g_hwnd, WM_SETICON, ICON_SMALL, (LPARAM)g_iconApp); }
    ShowWindow(g_hwnd, sw);
    UpdateWindow(g_hwnd);

    LOG(L"程序已启动，开始监控网络。");
    wchar_t b[256];
    swprintf_s(b, 256, L"检测地址：%s", g_cfg.targets.c_str()); LOG(b);
    swprintf_s(b, 256, L"每 %d 秒检测一次；断网后给 %d 分钟恢复期，再进入 %d 秒关机倒计时。",
               g_cfg.interval, g_cfg.recoveryMinutes, g_cfg.countdownSec); LOG(b);
    std::wstring gwNow = GetDefaultGateway();
    if (!gwNow.empty()) { swprintf_s(b, 256, L"检测到本机网关：%s", gwNow.c_str()); LOG(b); }

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    WSACleanup();
    OleUninitialize();
    return 0;
}
