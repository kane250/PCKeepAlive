// KeepAlive - Windows PC 保活工具（纯原生 C++ + Win32 API）
// 功能：鼠标键盘随机活动、防睡眠休眠、定期 Web 访问、开机自启

#include <windows.h>
#include <winhttp.h>
#include <string>
#include <vector>
#include <ctime>
#include <cstdio>

#include "input_simulator.h"
#include "sleep_preventer.h"
#include "web_access.h"
#include "config.h"
#include "startup.h"

// ─── 控件 ID ────────────────────────────────────────────────
#define IDC_CHK_MOUSE     1001
#define IDC_CHK_KEYBOARD  1002
#define IDC_CHK_SLEEP     1003
#define IDC_CHK_WEB       1004
#define IDC_CHK_AUTOSTART 1005
#define IDC_LB_URLS       1006
#define IDC_BTN_ADD       1007
#define IDC_BTN_DELETE    1008
#define IDC_BTN_CLEAR     1009
#define IDC_BTN_SAVE      1010
#define IDC_BTN_START     1011
#define IDC_BTN_STOP      1012
#define IDC_EDIT_LOG      1013
#define IDC_BTN_ADD_URL   1014
#define IDC_URL_EDIT      3001  // 添加网址对话框的输入框 ID（避免与 IDOK=1 冲突）

// ─── 定时器 ─────────────────────────────────────────────────
#define TIMER_MOUSE    1
#define TIMER_KEYBOARD 2

// ─── 全局状态 ───────────────────────────────────────────────
static HWND g_hwndMain = nullptr;
static HWND g_hwndLog = nullptr;
static HWND g_hwndLbUrls = nullptr;

static Config::Settings g_settings;
static std::wstring g_iniPath;

static bool g_running = false;
static HANDLE g_hWebThread = nullptr;
static volatile bool g_webStop = false;

static CRITICAL_SECTION g_logCs;

// ─── 系统托盘 ───────────────────────────────────────────────
static NOTIFYICONDATAW g_nid = {};
static UINT g_trayMsgId = 0;
static bool g_trayIconAdded = false;
static bool g_hiddenToTray = false;

// ─── 统一字体 ───────────────────────────────────────────────
static HFONT g_hFont = nullptr;
static HFONT g_hFontBold = nullptr;
static HFONT g_hFontLog = nullptr;

// ─── 随机间隔 ───────────────────────────────────────────────
// 基准值 ±50% 随机波动，最小 5 秒
static int RandomizeInterval(int baseSeconds)
{
    int minSec = baseSeconds / 2;
    if (minSec < 5) minSec = 5;
    int maxSec = baseSeconds + baseSeconds / 2;
    int range = maxSec - minSec + 1;
    return minSec + (rand() % range);
}

// ─── 日志 ───────────────────────────────────────────────────
static void Log(const std::wstring& msg)
{
    std::wstring line = L"[" + std::to_wstring(time(nullptr) % 86400) + L"] " + msg + L"\n";
    EnterCriticalSection(&g_logCs);
    if (g_hwndLog) {
        int len = GetWindowTextLengthW(g_hwndLog);
        SendMessageW(g_hwndLog, EM_SETSEL, len, len);
        SendMessageW(g_hwndLog, EM_REPLACESEL, 0, (LPARAM)line.c_str());
    }
    LeaveCriticalSection(&g_logCs);

    // 同时写入日志文件（用于无窗口时诊断）
    FILE* fp = nullptr;
    _wfopen_s(&fp, (g_iniPath.substr(0, g_iniPath.size() - 10) + L"log.txt").c_str(), L"a, ccs=UTF-8");
    if (fp) {
        fputws(line.c_str(), fp);
        fclose(fp);
    }
}

// ─── InputSim 实现 ──────────────────────────────────────────
namespace InputSim {

void MoveMouse(int range)
{
    POINT pt;
    GetCursorPos(&pt);
    int dx = (rand() % (2 * range + 1)) - range;
    int dy = (rand() % (2 * range + 1)) - range;
    if (dx == 0 && dy == 0) dx = 1;
    SetCursorPos(pt.x + dx, pt.y + dy);
    Log(L"鼠标移动: (" + std::to_wstring(pt.x) + L"," + std::to_wstring(pt.y) +
        L") -> (" + std::to_wstring(pt.x + dx) + L"," + std::to_wstring(pt.y + dy) + L")");
}

void SendKeyboardActivity()
{
    INPUT inputs[2] = {};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = VK_SHIFT;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = VK_SHIFT;
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, inputs, sizeof(INPUT));
    Log(L"键盘活动: Shift down/up");
}

} // namespace InputSim

// ─── SleepPrevent 实现 ──────────────────────────────────────
namespace SleepPrevent {

static bool g_preventing = false;

void StartPreventSleep()
{
    if (g_preventing) return;
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);
    g_preventing = true;
    Log(L"已启动阻止睡眠/休眠");
}

void StopPreventSleep()
{
    if (!g_preventing) return;
    SetThreadExecutionState(ES_CONTINUOUS);
    g_preventing = false;
    Log(L"已恢复默认电源管理");
}

} // namespace SleepPrevent

// ─── WebAccess 实现 ─────────────────────────────────────────
namespace WebAccess {

int AccessUrl(const std::wstring& url, int timeoutSeconds)
{
    HINTERNET hSession = WinHttpOpen(L"KeepAlive/1.0",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return 0;

    // 解析 URL 中的主机名和路径
    std::wstring host, path = L"/";
    size_t pos = url.find(L"://");
    if (pos != std::wstring::npos) {
        size_t hostStart = pos + 3;
        size_t hostEnd = url.find(L'/', hostStart);
        if (hostEnd == std::wstring::npos) hostEnd = url.size();
        host = url.substr(hostStart, hostEnd - hostStart);
        if (hostEnd < url.size()) path = url.substr(hostEnd);
    }
    if (host.empty()) host = L"www.baidu.com";

    bool isHttps = (url.find(L"https://") == 0);
    HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(),
        isHttps ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT, 0);
    if (!hConnect) { WinHttpCloseHandle(hSession); return 0; }

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path.c_str(),
        nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
        isHttps ? WINHTTP_FLAG_SECURE : 0);
    if (!hRequest) { WinHttpCloseHandle(hConnect); WinHttpCloseHandle(hSession); return 0; }

    WinHttpSetTimeouts(hRequest, timeoutSeconds * 1000, timeoutSeconds * 1000,
                       timeoutSeconds * 1000, timeoutSeconds * 1000);

    BOOL bResult = WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
        WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    if (bResult)
        bResult = WinHttpReceiveResponse(hRequest, nullptr);

    DWORD statusCode = 0;
    if (bResult) {
        DWORD bufSize = sizeof(statusCode);
        WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &bufSize, WINHTTP_NO_HEADER_INDEX);
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);

    return (int)statusCode;
}

void AccessAllUrls(const std::vector<std::wstring>& urls, int timeoutSeconds,
                   void (*logFn)(const std::wstring&))
{
    for (const auto& rawUrl : urls) {
        std::wstring url = rawUrl;
        // 去除首尾空格
        while (!url.empty() && (url.front() == L' ' || url.front() == L'\t')) url.erase(0, 1);
        while (!url.empty() && (url.back() == L' ' || url.back() == L'\t')) url.pop_back();
        if (url.empty()) continue;

        // 补全协议
        if (url.find(L"://") == std::wstring::npos)
            url = L"https://" + url;

        int code = AccessUrl(url, timeoutSeconds);
        if (logFn) {
            logFn(L"Web访问 " + url + L" -> " + std::to_wstring(code) +
                  (code >= 200 && code < 300 ? L" OK" : L" FAIL"));
        }
    }
}

} // namespace WebAccess

// ─── Config 实现 ────────────────────────────────────────────
namespace Config {

Settings Load(const std::wstring& iniPath)
{
    Settings s;
    wchar_t buf[256];

    GetPrivateProfileStringW(L"Settings", L"EnableMouse", L"1", buf, 256, iniPath.c_str());
    s.enableMouse = (wcscmp(buf, L"1") == 0 || wcscmp(buf, L"true") == 0);
    GetPrivateProfileStringW(L"Settings", L"EnableKeyboard", L"1", buf, 256, iniPath.c_str());
    s.enableKeyboard = (wcscmp(buf, L"1") == 0 || wcscmp(buf, L"true") == 0);
    GetPrivateProfileStringW(L"Settings", L"EnableSleep", L"1", buf, 256, iniPath.c_str());
    s.enableSleep = (wcscmp(buf, L"1") == 0 || wcscmp(buf, L"true") == 0);
    GetPrivateProfileStringW(L"Settings", L"EnableWeb", L"1", buf, 256, iniPath.c_str());
    s.enableWeb = (wcscmp(buf, L"1") == 0 || wcscmp(buf, L"true") == 0);

    s.mouseInterval = GetPrivateProfileIntW(L"Settings", L"MouseMoveInterval", 30, iniPath.c_str());
    s.keyboardInterval = GetPrivateProfileIntW(L"Settings", L"KeyboardMoveInterval", 60, iniPath.c_str());
    s.webInterval = GetPrivateProfileIntW(L"Settings", L"WebAccessInterval", 120, iniPath.c_str());
    s.mouseRange = GetPrivateProfileIntW(L"Settings", L"MouseMoveRange", 50, iniPath.c_str());
    s.webTimeout = GetPrivateProfileIntW(L"Settings", L"WebTimeout", 15, iniPath.c_str());

    // 读取网址列表
    for (int i = 1; i <= 50; i++) {
        wchar_t key[32];
        swprintf_s(key, 32, L"Url%d", i);
        GetPrivateProfileStringW(L"Urls", key, L"", buf, 256, iniPath.c_str());
        if (buf[0] == 0) break;
        s.urls.push_back(buf);
    }

    return s;
}

void Save(const std::wstring& iniPath, const Settings& s)
{
    WritePrivateProfileStringW(L"Settings", L"EnableMouse",
        s.enableMouse ? L"1" : L"0", iniPath.c_str());
    WritePrivateProfileStringW(L"Settings", L"EnableKeyboard",
        s.enableKeyboard ? L"1" : L"0", iniPath.c_str());
    WritePrivateProfileStringW(L"Settings", L"EnableSleep",
        s.enableSleep ? L"1" : L"0", iniPath.c_str());
    WritePrivateProfileStringW(L"Settings", L"EnableWeb",
        s.enableWeb ? L"1" : L"0", iniPath.c_str());

    wchar_t val[16];
    swprintf_s(val, 16, L"%d", s.mouseInterval);
    WritePrivateProfileStringW(L"Settings", L"MouseMoveInterval", val, iniPath.c_str());
    swprintf_s(val, 16, L"%d", s.keyboardInterval);
    WritePrivateProfileStringW(L"Settings", L"KeyboardMoveInterval", val, iniPath.c_str());
    swprintf_s(val, 16, L"%d", s.webInterval);
    WritePrivateProfileStringW(L"Settings", L"WebAccessInterval", val, iniPath.c_str());
    swprintf_s(val, 16, L"%d", s.mouseRange);
    WritePrivateProfileStringW(L"Settings", L"MouseMoveRange", val, iniPath.c_str());
    swprintf_s(val, 16, L"%d", s.webTimeout);
    WritePrivateProfileStringW(L"Settings", L"WebTimeout", val, iniPath.c_str());

    // 先清空 Urls 节
    WritePrivateProfileStringW(L"Urls", nullptr, nullptr, iniPath.c_str());
    for (size_t i = 0; i < s.urls.size(); i++) {
        wchar_t key[32];
        swprintf_s(key, 32, L"Url%zu", i + 1);
        WritePrivateProfileStringW(L"Urls", key, s.urls[i].c_str(), iniPath.c_str());
    }
}

} // namespace Config

// ─── Startup 实现 ───────────────────────────────────────────
namespace Startup {

static const wchar_t* RUN_KEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t* VALUE_NAME = L"KeepAlive";

bool IsAutoStartEnabled()
{
    HKEY hKey;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return false;
    DWORD type = 0, size = 0;
    LONG ret = RegQueryValueExW(hKey, VALUE_NAME, nullptr, &type, nullptr, &size);
    RegCloseKey(hKey);
    return (ret == ERROR_SUCCESS && type == REG_SZ);
}

bool EnableAutoStart()
{
    wchar_t exePath[MAX_PATH];
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    HKEY hKey;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS)
        return false;
    RegSetValueExW(hKey, VALUE_NAME, 0, REG_SZ, (const BYTE*)exePath,
        (wcslen(exePath) + 1) * sizeof(wchar_t));
    RegCloseKey(hKey);
    return true;
}

bool DisableAutoStart()
{
    HKEY hKey;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS)
        return false;
    RegDeleteValueW(hKey, VALUE_NAME);
    RegCloseKey(hKey);
    return true;
}

} // namespace Startup

// ─── 后台线程 ───────────────────────────────────────────────
static DWORD WINAPI WebThreadProc(LPVOID)
{
    while (!g_webStop) {
        int waitSec = RandomizeInterval(g_settings.webInterval);
        for (int i = 0; i < waitSec * 10 && !g_webStop; i++)
            Sleep(100);
        if (g_webStop) break;
        WebAccess::AccessAllUrls(g_settings.urls, g_settings.webTimeout, Log);
    }
    return 0;
}

// ─── 配置收集 ───────────────────────────────────────────────
static void CollectSettingsFromUI()
{
    g_settings.enableMouse = (IsDlgButtonChecked(g_hwndMain, IDC_CHK_MOUSE) == BST_CHECKED);
    g_settings.enableKeyboard = (IsDlgButtonChecked(g_hwndMain, IDC_CHK_KEYBOARD) == BST_CHECKED);
    g_settings.enableSleep = (IsDlgButtonChecked(g_hwndMain, IDC_CHK_SLEEP) == BST_CHECKED);
    g_settings.enableWeb = (IsDlgButtonChecked(g_hwndMain, IDC_CHK_WEB) == BST_CHECKED);

    // 收集网址列表
    g_settings.urls.clear();
    int count = (int)SendMessageW(g_hwndLbUrls, LB_GETCOUNT, 0, 0);
    for (int i = 0; i < count; i++) {
        int len = (int)SendMessageW(g_hwndLbUrls, LB_GETTEXTLEN, i, 0);
        std::wstring url(len + 1, L'\0');
        SendMessageW(g_hwndLbUrls, LB_GETTEXT, i, (LPARAM)url.data());
        url.resize(len);
        g_settings.urls.push_back(url);
    }
}

// ─── 添加网址前置声明 ─────────────────────────────────────
static void AddUrlDialog(HWND parent);

// ─── 窗口过程 ───────────────────────────────────────────────
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    // 系统托盘回调消息（运行时注册，不能用作 case 标签）
    if (g_trayMsgId && msg == g_trayMsgId) {
        switch (lp) {
        case WM_LBUTTONDBLCLK:
            ShowWindow(hwnd, SW_RESTORE);
            SetForegroundWindow(hwnd);
            break;
        case WM_RBUTTONUP: {
            HMENU hMenu = CreatePopupMenu();
            AppendMenuW(hMenu, MF_STRING, 2001, L"显示窗口");
            AppendMenuW(hMenu, MF_STRING, 2002, L"退出");
            POINT pt;
            GetCursorPos(&pt);
            SetForegroundWindow(hwnd);
            TrackPopupMenu(hMenu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
            PostMessageW(hwnd, WM_NULL, 0, 0);
            DestroyMenu(hMenu);
            break;
        }
        }
        return 0;
    }

    switch (msg) {
    case WM_CREATE: {
        Log(L"WM_CREATE: 开始创建控件");

        // 创建统一字体（微软雅黑）
        g_hFont = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei");
        g_hFontBold = CreateFontW(-16, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei");
        g_hFontLog = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Consolas");

        // 功能开关 GroupBox
        CreateWindowW(L"BUTTON", L"功能开关", WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
            12, 12, 536, 146, hwnd, nullptr, nullptr, nullptr);
        // 复选框统一左对齐，间距 26
        CreateWindowW(L"BUTTON", L"鼠标随机移动", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
            30, 40, 200, 24, hwnd, (HMENU)IDC_CHK_MOUSE, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"键盘随机活动", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
            30, 66, 200, 24, hwnd, (HMENU)IDC_CHK_KEYBOARD, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"阻止睡眠/休眠", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
            30, 92, 200, 24, hwnd, (HMENU)IDC_CHK_SLEEP, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"定期 Web 访问", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
            30, 118, 200, 24, hwnd, (HMENU)IDC_CHK_WEB, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"开机自动启动", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
            30, 144, 200, 24, hwnd, (HMENU)IDC_CHK_AUTOSTART, nullptr, nullptr);

        // 网址列表 GroupBox
        CreateWindowW(L"BUTTON", L"网址列表", WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
            12, 164, 536, 116, hwnd, nullptr, nullptr, nullptr);
        g_hwndLbUrls = CreateWindowW(L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | LBS_NOTIFY | WS_VSCROLL | LBS_EXTENDEDSEL,
            22, 188, 396, 80, hwnd, (HMENU)IDC_LB_URLS, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"添加", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            430, 190, 76, 26, hwnd, (HMENU)IDC_BTN_ADD, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"删除选中", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            430, 222, 76, 26, hwnd, (HMENU)IDC_BTN_DELETE, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"清空", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            430, 254, 76, 26, hwnd, (HMENU)IDC_BTN_CLEAR, nullptr, nullptr);

        // 运行日志 GroupBox
        CreateWindowW(L"BUTTON", L"运行日志", WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
            12, 288, 536, 312, hwnd, nullptr, nullptr, nullptr);
        CreateWindowW(L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_MULTILINE | ES_READONLY | WS_VSCROLL,
            22, 312, 516, 276, hwnd, (HMENU)IDC_EDIT_LOG, nullptr, nullptr);

        // 底部按钮（统一宽度 90，右对齐，间距 10）
        CreateWindowW(L"BUTTON", L"保存配置", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            258, 620, 90, 30, hwnd, (HMENU)IDC_BTN_SAVE, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"启动", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            358, 620, 90, 30, hwnd, (HMENU)IDC_BTN_START, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"停止", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            458, 620, 90, 30, hwnd, (HMENU)IDC_BTN_STOP, nullptr, nullptr);

        g_hwndLog = GetDlgItem(hwnd, IDC_EDIT_LOG);

        // 为所有子控件设置统一字体
        EnumChildWindows(hwnd, [](HWND hChild, LPARAM lParam) -> BOOL {
            SendMessageW(hChild, WM_SETFONT, (WPARAM)g_hFont, MAKELPARAM(TRUE, 0));
            return TRUE;
        }, 0);
        SendMessageW(g_hwndLog, WM_SETFONT, (WPARAM)g_hFontLog, MAKELPARAM(TRUE, 0));

        // 系统托盘图标（右下角）
        g_trayMsgId = RegisterWindowMessageW(L"KeepAliveTrayMsg");
        g_nid.cbSize = sizeof(g_nid);
        g_nid.hWnd = hwnd;
        g_nid.uID = 1;
        g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        g_nid.uCallbackMessage = g_trayMsgId;
        g_nid.hIcon = LoadIcon(nullptr, IDI_INFORMATION);
        wcscpy_s(g_nid.szTip, L"PC KeepAlive - PC保活工具");
        Shell_NotifyIconW(NIM_ADD, &g_nid);
        g_trayIconAdded = true;
        Log(L"WM_CREATE: 控件和托盘图标创建完成");
        break;
    }

    case WM_CTLCOLORSTATIC: {
        HDC hdc = (HDC)wp;
        SetBkMode(hdc, TRANSPARENT);
        return (INT_PTR)GetSysColorBrush(COLOR_BTNFACE);
    }

    case WM_CTLCOLOREDIT: {
        // 日志区深色背景
        if ((HWND)lp == g_hwndLog) {
            HDC hdc = (HDC)wp;
            SetBkColor(hdc, RGB(30, 30, 30));
            SetTextColor(hdc, RGB(212, 212, 212));
            SetBkMode(hdc, OPAQUE);
            return (INT_PTR)GetStockObject(BLACK_BRUSH);
        }
        break;
    }

    case WM_CLOSE: {
        // 关闭按钮 → 最小化到托盘
        ShowWindow(hwnd, SW_HIDE);
        g_hiddenToTray = true;
        Log(L"程序已最小化到系统托盘，双击图标恢复窗口。");
        break;
    }

    case WM_COMMAND: {
        int id = LOWORD(wp);
        switch (id) {
        case IDC_BTN_ADD: {
            AddUrlDialog(hwnd);
            break;
        }
        case IDC_BTN_DELETE: {
            int sel = (int)SendMessageW(g_hwndLbUrls, LB_GETCURSEL, 0, 0);
            if (sel != LB_ERR)
                SendMessageW(g_hwndLbUrls, LB_DELETESTRING, sel, 0);
            break;
        }
        case IDC_BTN_CLEAR: {
            SendMessageW(g_hwndLbUrls, LB_RESETCONTENT, 0, 0);
            break;
        }
        case IDC_BTN_SAVE: {
            CollectSettingsFromUI();
            Config::Save(g_iniPath, g_settings);
            Log(L"配置已保存到 config.ini");
            break;
        }
        case IDC_BTN_START: {
            if (g_running) break;
            CollectSettingsFromUI();
            Config::Save(g_iniPath, g_settings); // 启动时自动保存

            g_running = true;
            g_webStop = false;
            Log(L"=== 启动保活 ===");

            if (g_settings.enableSleep)
                SleepPrevent::StartPreventSleep();

            if (g_settings.enableMouse) {
                int ms = RandomizeInterval(g_settings.mouseInterval) * 1000;
                SetTimer(hwnd, TIMER_MOUSE, ms, nullptr);
                Log(L"鼠标移动定时器已启动（基准" + std::to_wstring(g_settings.mouseInterval) + L"秒，随机" + std::to_wstring(ms/1000) + L"秒）");
            }
            if (g_settings.enableKeyboard) {
                int ms = RandomizeInterval(g_settings.keyboardInterval) * 1000;
                SetTimer(hwnd, TIMER_KEYBOARD, ms, nullptr);
                Log(L"键盘活动定时器已启动（基准" + std::to_wstring(g_settings.keyboardInterval) + L"秒，随机" + std::to_wstring(ms/1000) + L"秒）");
            }
            if (g_settings.enableWeb && !g_settings.urls.empty()) {
                g_hWebThread = CreateThread(nullptr, 0, WebThreadProc, nullptr, 0, nullptr);
                Log(L"Web 访问线程已启动（" + std::to_wstring(g_settings.webInterval) + L"秒）");
            } else if (g_settings.enableWeb) {
                Log(L"Web 访问已启用，但网址列表为空");
            }
            Log(L"保活已启动");
            break;
        }
        case IDC_BTN_STOP: {
            if (!g_running) break;
            g_running = false;
            g_webStop = true;

            KillTimer(hwnd, TIMER_MOUSE);
            KillTimer(hwnd, TIMER_KEYBOARD);

            SleepPrevent::StopPreventSleep();

            if (g_hWebThread) {
                WaitForSingleObject(g_hWebThread, 5000);
                CloseHandle(g_hWebThread);
                g_hWebThread = nullptr;
            }

            Log(L"=== 停止保活 ===");
            Log(L"保活已停止");
            break;
        }
        case IDC_CHK_AUTOSTART: {
            bool enabled = (IsDlgButtonChecked(hwnd, IDC_CHK_AUTOSTART) == BST_CHECKED);
            bool ok = enabled ? Startup::EnableAutoStart() : Startup::DisableAutoStart();
            if (ok)
                Log(enabled ? L"已启用开机自动启动" : L"已禁用开机自动启动");
            else {
                Log(enabled ? L"启用开机启动失败" : L"禁用开机启动失败");
                CheckDlgButton(hwnd, IDC_CHK_AUTOSTART,
                    Startup::IsAutoStartEnabled() ? BST_CHECKED : BST_UNCHECKED);
            }
            break;
        }
        case 2001: // 显示窗口
            ShowWindow(hwnd, SW_RESTORE);
            SetForegroundWindow(hwnd);
            break;
        case 2002: // 退出
            if (g_trayIconAdded) {
                Shell_NotifyIconW(NIM_DELETE, &g_nid);
                g_trayIconAdded = false;
            }
            DestroyWindow(hwnd);
            break;
        }
        break;
    }

    case WM_TIMER: {
        if (wp == 999) {
            // 开机自启延迟启动
            KillTimer(hwnd, 999);
            Log(L"开机自启，自动开始保活");
            SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(IDC_BTN_START, BN_CLICKED), 0);
        } else if (wp == TIMER_MOUSE && g_settings.enableMouse) {
            InputSim::MoveMouse(g_settings.mouseRange);
            // 重新设置随机间隔
            int ms = RandomizeInterval(g_settings.mouseInterval) * 1000;
            SetTimer(hwnd, TIMER_MOUSE, ms, nullptr);
        } else if (wp == TIMER_KEYBOARD && g_settings.enableKeyboard) {
            InputSim::SendKeyboardActivity();
            // 重新设置随机间隔
            int ms = RandomizeInterval(g_settings.keyboardInterval) * 1000;
            SetTimer(hwnd, TIMER_KEYBOARD, ms, nullptr);
        }
        break;
    }

    case WM_DESTROY: {
        g_running = false;
        g_webStop = true;
        KillTimer(hwnd, TIMER_MOUSE);
        KillTimer(hwnd, TIMER_KEYBOARD);
        SleepPrevent::StopPreventSleep();
        if (g_hWebThread) {
            WaitForSingleObject(g_hWebThread, 3000);
            CloseHandle(g_hWebThread);
        }
        PostQuitMessage(0);
        break;
    }

    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    return 0;
}

// ─── 添加网址对话框窗口过程 ─────────────────────────────
static LRESULT CALLBACK AddUrlWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_COMMAND: {
        int code = HIWORD(wp);
        int id = LOWORD(wp);
        // 仅响应按钮点击的 BN_CLICKED，屏蔽 EN_SETFOCUS/EN_CHANGE 等输入框通知
        if (code != BN_CLICKED) break;
        if (id == IDOK) {
            HWND hEdit = GetDlgItem(hwnd, IDC_URL_EDIT);
            int len = GetWindowTextLengthW(hEdit);
            std::wstring url(len, L'\0');
            GetWindowTextW(hEdit, url.data(), len + 1);
            url.resize(len);
            if (!url.empty())
                SendMessageW(g_hwndLbUrls, LB_ADDSTRING, 0, (LPARAM)url.c_str());
            DestroyWindow(hwnd);
        } else if (id == IDCANCEL) {
            DestroyWindow(hwnd);
        }
        break;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        break;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    return 0;
}

// ─── 添加网址 ───────────────────────────────────────────────
static void AddUrlDialog(HWND parent)
{
    // 注册自定义窗口类
    static bool classRegistered = false;
    if (!classRegistered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = AddUrlWndProc;
        wc.hInstance = (HINSTANCE)GetWindowLongPtrW(parent, GWLP_HINSTANCE);
        wc.lpszClassName = L"KeepAliveAddUrlWnd";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        RegisterClassExW(&wc);
        classRegistered = true;
    }

    HWND hDlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"KeepAliveAddUrlWnd", L"添加网址",
        WS_POPUP | WS_CAPTION | WS_SYSMENU,
        CW_USEDEFAULT, CW_USEDEFAULT, 360, 160,
        parent, nullptr, nullptr, nullptr);

    CreateWindowW(L"STATIC", L"请输入网址（如 https://www.example.com）",
        WS_CHILD | WS_VISIBLE, 10, 10, 340, 20, hDlg, nullptr, nullptr, nullptr);
    HWND hEdit = CreateWindowW(L"EDIT", L"https://", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
        10, 35, 340, 24, hDlg, (HMENU)IDC_URL_EDIT, nullptr, nullptr);
    CreateWindowW(L"BUTTON", L"确定", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
        130, 70, 70, 26, hDlg, (HMENU)IDOK, nullptr, nullptr);
    CreateWindowW(L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        210, 70, 70, 26, hDlg, (HMENU)IDCANCEL, nullptr, nullptr);

    // 居中到父窗口
    RECT rcParent, rcDlg;
    GetWindowRect(parent, &rcParent);
    GetWindowRect(hDlg, &rcDlg);
    int x = rcParent.left + (rcParent.right - rcParent.left - (rcDlg.right - rcDlg.left)) / 2;
    int y = rcParent.top + (rcParent.bottom - rcParent.top - (rcDlg.bottom - rcDlg.top)) / 2;
    SetWindowPos(hDlg, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);

    ShowWindow(hDlg, SW_SHOW);
    SetForegroundWindow(hDlg);

    // 模态：禁用父窗口，把焦点交给输入框
    EnableWindow(parent, FALSE);
    SetFocus(hEdit);

    // 模态消息循环
    MSG msg;
    while (IsWindow(hDlg)) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) break;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!IsWindow(hDlg)) break;
        WaitMessage();
    }

    // 恢复父窗口
    EnableWindow(parent, TRUE);
    SetForegroundWindow(parent);
}

// ─── WinMain ────────────────────────────────────────────────
int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int nCmdShow)
{
    InitializeCriticalSection(&g_logCs);
    srand((unsigned)time(nullptr));

    // 配置文件路径
    wchar_t exePath[MAX_PATH];
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring::size_type pos = std::wstring(exePath).find_last_of(L"\\/");
    std::wstring dir = (pos != std::wstring::npos) ? std::wstring(exePath).substr(0, pos) : L".";
    g_iniPath = dir + L"\\config.ini";

    // 立即写启动日志到文件（诊断用）
    {
        std::wstring logPath = dir + L"\\log.txt";
        FILE* fp = nullptr;
        _wfopen_s(&fp, logPath.c_str(), L"w, ccs=UTF-8");
        if (fp) {
            fwprintf(fp, L"KeepAlive 启动\n");
            fwprintf(fp, L"exe路径: %s\n", exePath);
            fwprintf(fp, L"工作目录: %s\n", dir.c_str());
            fwprintf(fp, L"配置文件: %s\n", g_iniPath.c_str());
            fclose(fp);
        }
    }

    // 加载配置
    g_settings = Config::Load(g_iniPath);

    // 注册窗口类
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = L"KeepAliveWnd";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    if (!RegisterClassExW(&wc)) {
        // 注册失败，写日志
        FILE* fp = nullptr;
        _wfopen_s(&fp, (dir + L"\\log.txt").c_str(), L"a, ccs=UTF-8");
        if (fp) { fwprintf(fp, L"RegisterClassExW 失败, err=%lu\n", GetLastError()); fclose(fp); }
        return 1;
    }

    // 创建主窗口
    g_hwndMain = CreateWindowExW(0, L"KeepAliveWnd", L"PC KeepAlive - PC保活工具",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 560, 680,
        nullptr, nullptr, hInst, nullptr);

    if (!g_hwndMain) {
        FILE* fp = nullptr;
        _wfopen_s(&fp, (dir + L"\\log.txt").c_str(), L"a, ccs=UTF-8");
        if (fp) { fwprintf(fp, L"CreateWindowExW 失败, err=%lu\n", GetLastError()); fclose(fp); }
        MessageBoxW(nullptr, L"窗口创建失败，请查看 log.txt", L"PC KeepAlive", MB_OK | MB_ICONERROR);
        return 1;
    }

    // 设置初始状态
    CheckDlgButton(g_hwndMain, IDC_CHK_MOUSE, g_settings.enableMouse ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwndMain, IDC_CHK_KEYBOARD, g_settings.enableKeyboard ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwndMain, IDC_CHK_SLEEP, g_settings.enableSleep ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwndMain, IDC_CHK_WEB, g_settings.enableWeb ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(g_hwndMain, IDC_CHK_AUTOSTART, Startup::IsAutoStartEnabled() ? BST_CHECKED : BST_UNCHECKED);

    // 填充网址列表
    for (const auto& url : g_settings.urls) {
        SendMessageW(g_hwndLbUrls, LB_ADDSTRING, 0, (LPARAM)url.c_str());
    }

    ShowWindow(g_hwndMain, nCmdShow);
    UpdateWindow(g_hwndMain);

    // 写窗口创建成功日志
    {
        FILE* fp = nullptr;
        _wfopen_s(&fp, (dir + L"\\log.txt").c_str(), L"a, ccs=UTF-8");
        if (fp) { fwprintf(fp, L"主窗口已创建并显示\n"); fclose(fp); }
    }

    Log(L"PC KeepAlive 已就绪，点击「启动」开始保活。");

    // 开机自启时自动启动
    if (Startup::IsAutoStartEnabled()) {
        // 延迟启动
        SetTimer(g_hwndMain, 999, 1000, nullptr);
    }

    // 消息循环
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessageW(g_hwndMain, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    DeleteCriticalSection(&g_logCs);
    return (int)msg.wParam;
}
