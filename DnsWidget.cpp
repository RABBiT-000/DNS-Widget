// DnsWidget.cpp - Win32 desktop widget for quick custom DNS preset switching.
// Features: preset switching (netsh), opacity, start-with-Windows (Task Scheduler, elevated),
// custom widget size / colors / font, always-on-top, draggable, scrollable, persistent INI config.

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define _WIN32_WINNT 0x0601
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <iphlpapi.h>
#include <shlobj.h>
#include <string>
#include <vector>
#include <algorithm>
#include <cwchar>

#ifdef _MSC_VER
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#endif

// ------------------------------------------------------------------ types
struct Preset { std::wstring name, d1, d2; };

struct Config {
    int w = 280, h = 340;
    int opacity = 92;                       // percent 20..100
    int x = 0, y = 0; bool hasPos = false;
    COLORREF bg = RGB(30, 32, 40), fg = RGB(236, 238, 244), accent = RGB(0, 132, 255);
    wchar_t font[LF_FACESIZE] = L"Segoe UI";
    int fontPt = 10; bool bold = false, italic = false;
    bool topmost = true;
    bool desktopOnly = false;
    std::vector<Preset> presets;
};

struct AdapterInfo { std::wstring name; std::vector<std::wstring> dns; };

// ------------------------------------------------------------------ globals
static HINSTANCE g_hInst;
static HWND g_hMain = NULL, g_hSettings = NULL;
static Config g_cfg;
static int g_dpi = 96;
static HFONT g_fMain, g_fSmall, g_fTitle, g_fSym, g_fUi;
static int g_lineH = 16, g_smallH = 12;
static int g_hoverRow = -1, g_hoverBtn = 0, g_scroll = 0;
static bool g_busy = false, g_tracking = false;
static std::wstring g_msg;                         // transient status message
static std::vector<std::wstring> g_curDns;         // current DNS servers of primary adapter
static std::wstring g_ini;

static const UINT WM_APPLY_DONE = WM_APP + 1;
static const UINT_PTR TMR_REFRESH = 1, TMR_MSG = 2, TMR_ZORDER = 3;

static int S(int v) { return MulDiv(v, g_dpi, 96); }

static COLORREF Mix(COLORREF a, COLORREF b, int pct) {
    return RGB((GetRValue(a) * (100 - pct) + GetRValue(b) * pct) / 100,
               (GetGValue(a) * (100 - pct) + GetGValue(b) * pct) / 100,
               (GetBValue(a) * (100 - pct) + GetBValue(b) * pct) / 100);
}

// ------------------------------------------------------------------ process helpers
static std::wstring SysDir() { wchar_t p[MAX_PATH]; GetSystemDirectoryW(p, MAX_PATH); return p; }

static DWORD RunTool(const std::wstring& exe, const std::wstring& args) {
    std::wstring cmd = L"\"" + SysDir() + L"\\" + exe + L"\" " + args;
    std::vector<wchar_t> buf(cmd.begin(), cmd.end()); buf.push_back(0);
    STARTUPINFOW si = { sizeof si }; si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(NULL, buf.data(), NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) return (DWORD)-1;
    WaitForSingleObject(pi.hProcess, 20000);
    DWORD code = (DWORD)-1; GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    return code;
}

// ------------------------------------------------------------------ config
static void InitIniPath() {
    wchar_t p[MAX_PATH]; SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, p);
    std::wstring d = std::wstring(p) + L"\\DnsWidget"; CreateDirectoryW(d.c_str(), NULL);
    g_ini = d + L"\\config.ini";
}
static int RI(const wchar_t* k, int d) { return (int)GetPrivateProfileIntW(L"Widget", k, d, g_ini.c_str()); }
static void WI(const wchar_t* k, int v) { wchar_t b[32]; swprintf(b, 32, L"%d", v); WritePrivateProfileStringW(L"Widget", k, b, g_ini.c_str()); }

static std::vector<std::wstring> Split(const std::wstring& s, wchar_t c) {
    std::vector<std::wstring> r; size_t st = 0;
    for (;;) { size_t p = s.find(c, st); if (p == std::wstring::npos) { r.push_back(s.substr(st)); break; } r.push_back(s.substr(st, p - st)); st = p + 1; }
    return r;
}

static void DefaultPresets() {
    g_cfg.presets = {
        { L"Cloudflare", L"1.1.1.1", L"1.0.0.1" },
        { L"Google", L"8.8.8.8", L"8.8.4.4" },
        { L"Quad9", L"9.9.9.9", L"149.112.112.112" },
        { L"OpenDNS", L"208.67.222.222", L"208.67.220.220" },
        { L"AdGuard", L"94.140.14.14", L"94.140.15.15" },
    };
}

static void LoadConfig() {
    g_cfg.w = RI(L"Width", 280); g_cfg.h = RI(L"Height", 340);
    g_cfg.opacity = RI(L"Opacity", 92);
    g_cfg.bg = (COLORREF)RI(L"Bg", (int)RGB(30, 32, 40));
    g_cfg.fg = (COLORREF)RI(L"Fg", (int)RGB(236, 238, 244));
    g_cfg.accent = (COLORREF)RI(L"Accent", (int)RGB(0, 132, 255));
    GetPrivateProfileStringW(L"Widget", L"Font", L"Segoe UI", g_cfg.font, LF_FACESIZE, g_ini.c_str());
    g_cfg.fontPt = RI(L"FontPt", 10); g_cfg.bold = RI(L"Bold", 0) != 0; g_cfg.italic = RI(L"Italic", 0) != 0;
    g_cfg.topmost = RI(L"Topmost", 1) != 0;
    g_cfg.desktopOnly = RI(L"DesktopOnly", 0) != 0;
    g_cfg.hasPos = RI(L"HasPos", 0) != 0; g_cfg.x = RI(L"X", 0); g_cfg.y = RI(L"Y", 0);
    g_cfg.w = std::max(180, std::min(g_cfg.w, 900)); g_cfg.h = std::max(120, std::min(g_cfg.h, 1400));
    g_cfg.opacity = std::max(20, std::min(g_cfg.opacity, 100));
    g_cfg.fontPt = std::max(6, std::min(g_cfg.fontPt, 40));

    int n = (int)GetPrivateProfileIntW(L"Presets", L"Count", -1, g_ini.c_str());
    if (n < 0) { DefaultPresets(); return; }
    g_cfg.presets.clear();
    for (int i = 0; i < n; i++) {
        wchar_t key[16], val[512]; swprintf(key, 16, L"P%d", i);
        GetPrivateProfileStringW(L"Presets", key, L"", val, 512, g_ini.c_str());
        auto parts = Split(val, L'|');
        if (parts.size() >= 2 && !parts[0].empty()) g_cfg.presets.push_back({ parts[0], parts[1], parts.size() > 2 ? parts[2] : L"" });
    }
}

static void SaveConfig() {
    WI(L"Width", g_cfg.w); WI(L"Height", g_cfg.h); WI(L"Opacity", g_cfg.opacity);
    WI(L"Bg", (int)g_cfg.bg); WI(L"Fg", (int)g_cfg.fg); WI(L"Accent", (int)g_cfg.accent);
    WritePrivateProfileStringW(L"Widget", L"Font", g_cfg.font, g_ini.c_str());
    WI(L"FontPt", g_cfg.fontPt); WI(L"Bold", g_cfg.bold); WI(L"Italic", g_cfg.italic);
    WI(L"Topmost", g_cfg.topmost); WI(L"DesktopOnly", g_cfg.desktopOnly); WI(L"HasPos", g_cfg.hasPos); WI(L"X", g_cfg.x); WI(L"Y", g_cfg.y);
    WritePrivateProfileStringW(L"Presets", NULL, NULL, g_ini.c_str());
    wchar_t b[32]; swprintf(b, 32, L"%d", (int)g_cfg.presets.size());
    WritePrivateProfileStringW(L"Presets", L"Count", b, g_ini.c_str());
    for (size_t i = 0; i < g_cfg.presets.size(); i++) {
        std::wstring nm = g_cfg.presets[i].name; std::replace(nm.begin(), nm.end(), L'|', L' ');
        std::wstring v = nm + L"|" + g_cfg.presets[i].d1 + L"|" + g_cfg.presets[i].d2;
        swprintf(b, 32, L"P%d", (int)i);
        WritePrivateProfileStringW(L"Presets", b, v.c_str(), g_ini.c_str());
    }
}

// ------------------------------------------------------------------ autostart (elevated scheduled task)
static const wchar_t* TASK_NAME = L"DnsWidgetAutostart";

static bool AutostartEnabled() { return RunTool(L"schtasks.exe", std::wstring(L"/Query /TN ") + TASK_NAME) == 0; }

static std::wstring XmlEsc(const std::wstring& s) {
    std::wstring r;
    for (wchar_t c : s) { if (c == L'&') r += L"&amp;"; else if (c == L'<') r += L"&lt;"; else if (c == L'>') r += L"&gt;"; else r += c; }
    return r;
}

static bool SetAutostart(bool on) {
    if (!on) { RunTool(L"schtasks.exe", std::wstring(L"/Delete /F /TN ") + TASK_NAME); return !AutostartEnabled(); }
    wchar_t exe[MAX_PATH]; GetModuleFileNameW(NULL, exe, MAX_PATH);
    wchar_t user[256] = L"", dom[256] = L"";
    GetEnvironmentVariableW(L"USERNAME", user, 256); GetEnvironmentVariableW(L"USERDOMAIN", dom, 256);
    std::wstring who = XmlEsc(std::wstring(dom) + L"\\" + user);
    std::wstring xml =
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
        L"<Triggers><LogonTrigger><Enabled>true</Enabled><UserId>" + who + L"</UserId><Delay>PT5S</Delay></LogonTrigger></Triggers>\r\n"
        L"<Principals><Principal id=\"A\"><UserId>" + who + L"</UserId><LogonType>InteractiveToken</LogonType><RunLevel>HighestAvailable</RunLevel></Principal></Principals>\r\n"
        L"<Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy><DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>"
        L"<StopIfGoingOnBatteries>false</StopIfGoingOnBatteries><ExecutionTimeLimit>PT0S</ExecutionTimeLimit><Enabled>true</Enabled></Settings>\r\n"
        L"<Actions Context=\"A\"><Exec><Command>" + XmlEsc(exe) + L"</Command></Exec></Actions>\r\n</Task>\r\n";
    wchar_t tmp[MAX_PATH], tf[MAX_PATH]; GetTempPathW(MAX_PATH, tmp); GetTempFileNameW(tmp, L"dns", 0, tf);
    HANDLE f = CreateFileW(tf, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD wr; WORD bom = 0xFEFF; WriteFile(f, &bom, 2, &wr, NULL);
    WriteFile(f, xml.c_str(), (DWORD)(xml.size() * 2), &wr, NULL); CloseHandle(f);
    DWORD rc = RunTool(L"schtasks.exe", std::wstring(L"/Create /F /TN ") + TASK_NAME + L" /XML \"" + tf + L"\"");
    DeleteFileW(tf);
    return rc == 0;
}

// ------------------------------------------------------------------ network
static std::wstring SockToStr(const SOCKADDR* sa) {
    wchar_t b[80] = L"";
    if (sa->sa_family == AF_INET) InetNtopW(AF_INET, (void*)&((const SOCKADDR_IN*)sa)->sin_addr, b, 80);
    else if (sa->sa_family == AF_INET6) InetNtopW(AF_INET6, (void*)&((const SOCKADDR_IN6*)sa)->sin6_addr, b, 80);
    return b;
}

static std::vector<AdapterInfo> GetAdapters() {
    std::vector<AdapterInfo> res;
    ULONG len = 16000; std::vector<BYTE> buf; ULONG r;
    do {
        buf.resize(len);
        r = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST, NULL, (PIP_ADAPTER_ADDRESSES)buf.data(), &len);
    } while (r == ERROR_BUFFER_OVERFLOW);
    if (r != NO_ERROR) return res;
    for (int pass = 0; pass < 2 && res.empty(); pass++) {
        for (auto a = (PIP_ADAPTER_ADDRESSES)buf.data(); a; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp) continue;
            if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK || a->IfType == IF_TYPE_TUNNEL) continue;
            if (pass == 0 && !a->FirstGatewayAddress) continue;
            AdapterInfo ai; ai.name = a->FriendlyName;
            for (auto d = a->FirstDnsServerAddress; d; d = d->Next) {
                std::wstring s = SockToStr(d->Address.lpSockaddr);
                if (s.empty() || s.compare(0, 4, L"fec0") == 0) continue;   // ignore legacy site-local placeholders
                ai.dns.push_back(s);
            }
            res.push_back(ai);
        }
    }
    return res;
}

static bool RefreshCurrent() {
    auto ads = GetAdapters();
    std::vector<std::wstring> now;
    if (!ads.empty()) now = ads[0].dns;
    bool changed = now != g_curDns; g_curDns = now; return changed;
}

static bool ValidIp(const std::wstring& s) {
    IN_ADDR a4; IN6_ADDR a6;
    return InetPtonW(AF_INET, s.c_str(), &a4) == 1 || InetPtonW(AF_INET6, s.c_str(), &a6) == 1;
}

static bool SetFamily(const std::wstring& adapter, const wchar_t* fam, const std::vector<std::wstring>& list) {
    std::wstring base = std::wstring(L"interface ") + fam + L" ";
    std::wstring nm = L" name=\"" + adapter + L"\"";
    if (list.empty()) return RunTool(L"netsh.exe", base + L"set dnsservers" + nm + L" source=dhcp") == 0;
    bool ok = RunTool(L"netsh.exe", base + L"set dnsservers" + nm + L" source=static address=" + list[0] + L" validate=no") == 0;
    for (size_t i = 1; i < list.size(); i++)
        RunTool(L"netsh.exe", base + L"add dnsservers" + nm + L" address=" + list[i] + L" validate=no index=" + std::to_wstring(i + 1));
    return ok;
}

struct ApplyJob { bool dhcp; Preset p; HWND hwnd; };

static DWORD WINAPI ApplyThread(LPVOID lp) {
    ApplyJob* j = (ApplyJob*)lp;
    auto ads = GetAdapters(); int ok = 0;
    std::vector<std::wstring> v4, v6;
    if (!j->dhcp)
        for (auto& s : { j->p.d1, j->p.d2 }) { if (s.empty()) continue; (s.find(L':') != std::wstring::npos ? v6 : v4).push_back(s); }
    for (auto& a : ads) {
        bool good = SetFamily(a.name, L"ipv4", v4);
        SetFamily(a.name, L"ipv6", v6);
        if (good) ok++;
    }
    RunTool(L"ipconfig.exe", L"/flushdns");
    PostMessageW(j->hwnd, WM_APPLY_DONE, ok, (LPARAM)ads.size());
    delete j; return 0;
}

static void ShowMsg(const std::wstring& m, int ms = 4000) {
    g_msg = m; SetTimer(g_hMain, TMR_MSG, ms, NULL); InvalidateRect(g_hMain, NULL, FALSE);
}

static void StartApply(int row) {
    if (g_busy) return;
    ApplyJob* j = new ApplyJob(); j->hwnd = g_hMain;
    if (row >= (int)g_cfg.presets.size()) j->dhcp = true; else { j->dhcp = false; j->p = g_cfg.presets[row]; }
    g_busy = true; ShowMsg(L"Applying...", 30000);
    HANDLE t = CreateThread(NULL, 0, ApplyThread, j, 0, NULL);
    if (t) CloseHandle(t); else { delete j; g_busy = false; ShowMsg(L"Failed to start worker"); }
}

// ------------------------------------------------------------------ fonts / layout
static HFONT MkFont(const wchar_t* face, int pt, bool bold, bool italic) {
    return CreateFontW(-MulDiv(pt, g_dpi, 72), 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, italic, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
}

static void RebuildFonts() {
    for (HFONT* f : { &g_fMain, &g_fSmall, &g_fTitle, &g_fSym }) if (*f) { DeleteObject(*f); *f = NULL; }
    g_fMain = MkFont(g_cfg.font, g_cfg.fontPt, g_cfg.bold, g_cfg.italic);
    g_fSmall = MkFont(g_cfg.font, std::max(6, g_cfg.fontPt * 4 / 5), false, g_cfg.italic);
    g_fTitle = MkFont(g_cfg.font, g_cfg.fontPt, true, false);
    g_fSym = MkFont(L"Segoe UI Symbol", g_cfg.fontPt, false, false);
    HDC dc = GetDC(NULL); TEXTMETRICW tm;
    SelectObject(dc, g_fMain); GetTextMetricsW(dc, &tm); g_lineH = tm.tmHeight;
    SelectObject(dc, g_fSmall); GetTextMetricsW(dc, &tm); g_smallH = tm.tmHeight;
    ReleaseDC(NULL, dc);
}

static int HeaderH() { return g_lineH + g_smallH + S(18); }
static int RowH() { return g_lineH + g_smallH + S(16); }
static int RowCount() { return (int)g_cfg.presets.size() + 1; }

static int MaxScroll() {
    RECT c; GetClientRect(g_hMain, &c);
    return std::max(0, (int)(RowCount() * RowH() + S(8) - (c.bottom - HeaderH())));
}
static void ClampScroll() { g_scroll = std::max(0, std::min(g_scroll, MaxScroll())); }

static RECT BtnRect(int i) {   // 0 = gear, 1 = close
    RECT c; GetClientRect(g_hMain, &c);
    int sz = S(26), top = (HeaderH() - sz) / 2, right = c.right - S(8);
    int left = i == 1 ? right - sz : right - 2 * sz - S(2);
    return { left, top, left + sz, top + sz };
}

static int HitRow(int x, int y) {
    if (y < HeaderH()) return -1;
    int idx = (y - HeaderH() + g_scroll) / RowH();
    return idx >= 0 && idx < RowCount() ? idx : -1;
}
static int HitBtn(int x, int y) {
    for (int i = 0; i < 2; i++) { RECT r = BtnRect(i); POINT p = { x, y }; if (PtInRect(&r, p)) return i + 1; }
    return 0;
}

static int ActiveRow() {
    if (g_curDns.empty()) return -1;
    for (size_t i = 0; i < g_cfg.presets.size(); i++)
        if (_wcsicmp(g_cfg.presets[i].d1.c_str(), g_curDns[0].c_str()) == 0) return (int)i;
    return (int)g_cfg.presets.size();   // none matches -> treat as automatic/other
}

// ------------------------------------------------------------------ painting
static void DrawTxt(HDC dc, HFONT f, COLORREF c, const std::wstring& s, RECT r, UINT fl) {
    SelectObject(dc, f); SetTextColor(dc, c); SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, s.c_str(), -1, &r, fl | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
}
static void FillRc(HDC dc, const RECT& r, COLORREF c) { HBRUSH b = CreateSolidBrush(c); FillRect(dc, &r, b); DeleteObject(b); }

static std::wstring StatusText() {
    if (!g_msg.empty()) return g_msg;
    if (g_curDns.empty()) return L"No active network";
    std::wstring s = L"DNS: " + g_curDns[0];
    if (g_curDns.size() > 1) s += L", " + g_curDns[1];
    return s;
}

static void DoPaint(HWND h) {
    PAINTSTRUCT ps; HDC hdc = BeginPaint(h, &ps);
    RECT rc; GetClientRect(h, &rc); int W = rc.right, H = rc.bottom;
    HDC dc = CreateCompatibleDC(hdc); HBITMAP bm = CreateCompatibleBitmap(hdc, W, H); HGDIOBJ old = SelectObject(dc, bm);
    const COLORREF bg = g_cfg.bg, fg = g_cfg.fg, ac = g_cfg.accent, dim = Mix(fg, bg, 42);
    FillRc(dc, rc, bg);

    int hh = HeaderH(), rh = RowH();
    // header
    RECT hr = { 0, 0, W, hh }; FillRc(dc, hr, Mix(bg, fg, 6));
    RECT line = { 0, hh - 1, W, hh }; FillRc(dc, line, Mix(bg, fg, 14));
    RECT gb = BtnRect(0), cb = BtnRect(1);
    RECT tr = { S(14), S(8), gb.left - S(4), S(8) + g_lineH };
    DrawTxt(dc, g_fTitle, fg, L"DNS Switcher", tr, DT_LEFT | DT_TOP);
    RECT sr = { S(14), tr.bottom, gb.left - S(4), tr.bottom + g_smallH };
    DrawTxt(dc, g_fSmall, g_busy ? ac : dim, StatusText(), sr, DT_LEFT | DT_TOP);
    for (int i = 0; i < 2; i++) {
        RECT b = BtnRect(i);
        if (g_hoverBtn == i + 1) {
            HBRUSH br = CreateSolidBrush(i == 1 ? RGB(200, 50, 50) : Mix(bg, fg, 20)); SelectObject(dc, br); SelectObject(dc, GetStockObject(NULL_PEN));
            RoundRect(dc, b.left, b.top, b.right, b.bottom, S(8), S(8)); DeleteObject(br);
        }
        DrawTxt(dc, g_fSym, (i == 1 && g_hoverBtn == 2) ? RGB(255, 255, 255) : fg, i == 0 ? L"\u2699" : L"\u2715", b, DT_CENTER | DT_VCENTER);
    }

    // rows
    int save = SaveDC(dc); IntersectClipRect(dc, 0, hh, W, H);
    int active = ActiveRow();
    for (int i = 0; i < RowCount(); i++) {
        int top = hh + i * rh - g_scroll - 0;
        if (top + rh < hh || top > H) continue;
        RECT row = { S(6), top + S(2), W - S(6), top + rh - S(2) };
        bool isActive = i == active;
        if (isActive) FillRc(dc, row, Mix(bg, ac, 22));
        else if (i == g_hoverRow && !g_busy) FillRc(dc, row, Mix(bg, fg, 9));
        if (isActive) { RECT bar = { row.left, row.top + S(6), row.left + S(3), row.bottom - S(6) }; FillRc(dc, bar, ac); }
        bool isAuto = i >= (int)g_cfg.presets.size();
        std::wstring nm = isAuto ? L"Automatic (DHCP)" : g_cfg.presets[i].name;
        std::wstring ad = isAuto ? L"Obtain DNS from router" : g_cfg.presets[i].d1 + (g_cfg.presets[i].d2.empty() ? L"" : L"  \u00B7  " + g_cfg.presets[i].d2);
        RECT nr = { row.left + S(14), row.top + S(6), row.right - S(30), row.top + S(6) + g_lineH };
        RECT ar = { nr.left, nr.bottom, nr.right, nr.bottom + g_smallH };
        DrawTxt(dc, g_fMain, fg, nm, nr, DT_LEFT | DT_TOP);
        DrawTxt(dc, g_fSmall, dim, ad, ar, DT_LEFT | DT_TOP);
        if (isActive) { RECT ck = { row.right - S(30), row.top, row.right - S(6), row.bottom }; DrawTxt(dc, g_fSym, ac, L"\u2713", ck, DT_CENTER | DT_VCENTER); }
    }
    // scrollbar indicator
    int ms = MaxScroll();
    if (ms > 0) {
        int viewH = H - hh, total = RowCount() * rh + S(8);
        int th = std::max(S(20), viewH * viewH / total);
        int ty = hh + (int)((long long)(viewH - th) * g_scroll / ms);
        RECT t = { W - S(4), ty, W - S(1), ty + th }; FillRc(dc, t, Mix(bg, fg, 30));
    }
    RestoreDC(dc, save);

    // rounded border
    HRGN rg = CreateRoundRectRgn(0, 0, W + 1, H + 1, S(14), S(14));
    HBRUSH bb = CreateSolidBrush(Mix(bg, fg, 22)); FrameRgn(dc, rg, bb, 1, 1); DeleteObject(bb); DeleteObject(rg);

    BitBlt(hdc, 0, 0, W, H, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old); DeleteObject(bm); DeleteDC(dc);
    EndPaint(h, &ps);
}

// ------------------------------------------------------------------ desktop-only z-order
// The window that hosts the desktop icons (Progman or a WorkerW). Placing our window directly
// above it keeps the widget on the desktop but below every normal application window.
static HWND DesktopAnchor() {
    HWND prog = FindWindowW(L"Progman", NULL);
    if (prog && FindWindowExW(prog, NULL, L"SHELLDLL_DefView", NULL)) return prog;
    HWND w = NULL;
    while ((w = FindWindowExW(NULL, w, L"WorkerW", NULL)) != NULL)
        if (FindWindowExW(w, NULL, L"SHELLDLL_DefView", NULL)) return w;
    return prog;
}

static void EnforceDesktopZ() {
    if (!g_cfg.desktopOnly || !g_hMain) return;
    HWND a = DesktopAnchor(); if (!a) return;
    for (HWND w = GetWindow(g_hMain, GW_HWNDNEXT); w; w = GetWindow(w, GW_HWNDNEXT))
        if (w == a) return;                       // already above the desktop: nothing to do
    SetWindowPos(g_hMain, a, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

// ------------------------------------------------------------------ apply config live
static void UpdateRegion() {
    RECT c; GetClientRect(g_hMain, &c);
    SetWindowRgn(g_hMain, CreateRoundRectRgn(0, 0, c.right + 1, c.bottom + 1, S(14), S(14)), TRUE);
}

static void ApplyLive(bool save = true) {
    RebuildFonts();
    bool top = g_cfg.topmost && !g_cfg.desktopOnly;
    SetWindowPos(g_hMain, top ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, S(g_cfg.w), S(g_cfg.h), SWP_NOMOVE | SWP_NOACTIVATE);
    EnforceDesktopZ();
    SetLayeredWindowAttributes(g_hMain, 0, (BYTE)(g_cfg.opacity * 255 / 100), LWA_ALPHA);
    UpdateRegion(); ClampScroll();
    InvalidateRect(g_hMain, NULL, FALSE);
    if (save) SaveConfig();
}

// ------------------------------------------------------------------ preset edit dialog (modal)
struct EditCtx { Preset p; std::wstring title; bool ok = false, done = false; HWND eN = 0, e1 = 0, e2 = 0; };
enum { IDC_PN = 201, IDC_P1, IDC_P2 };

static void SetUiFont(HWND parent) {
    EnumChildWindows(parent, [](HWND c, LPARAM) -> BOOL { SendMessageW(c, WM_SETFONT, (WPARAM)g_fUi, TRUE); return TRUE; }, 0);
}

static LRESULT CALLBACK EditProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    EditCtx* c = (EditCtx*)GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (m) {
    case WM_CREATE: {
        c = (EditCtx*)((CREATESTRUCTW*)l)->lpCreateParams; SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)c);
        auto lbl = [&](const wchar_t* t, int y) { CreateWindowW(L"STATIC", t, WS_CHILD | WS_VISIBLE, S(14), S(y + 3), S(110), S(18), h, 0, g_hInst, 0); };
        auto edt = [&](const std::wstring& t, int y, int id) { return CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", t.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, S(130), S(y), S(200), S(24), h, (HMENU)(INT_PTR)id, g_hInst, 0); };
        lbl(L"Name", 14); c->eN = edt(c->p.name, 14, IDC_PN);
        lbl(L"Primary DNS", 46); c->e1 = edt(c->p.d1, 46, IDC_P1);
        lbl(L"Secondary DNS", 78); c->e2 = edt(c->p.d2, 78, IDC_P2);
        CreateWindowW(L"BUTTON", L"OK", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, S(160), S(118), S(80), S(26), h, (HMENU)IDOK, g_hInst, 0);
        CreateWindowW(L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(250), S(118), S(80), S(26), h, (HMENU)IDCANCEL, g_hInst, 0);
        SetUiFont(h); SetFocus(c->eN); return 0; }
    case WM_COMMAND:
        if (LOWORD(w) == IDOK) {
            wchar_t a[256], b[128], d[128];
            GetWindowTextW(c->eN, a, 256); GetWindowTextW(c->e1, b, 128); GetWindowTextW(c->e2, d, 128);
            auto trim = [](std::wstring s) { size_t i = s.find_first_not_of(L" \t"), j = s.find_last_not_of(L" \t"); return i == std::wstring::npos ? std::wstring() : s.substr(i, j - i + 1); };
            std::wstring n = trim(a), p1 = trim(b), p2 = trim(d);
            if (n.empty()) { MessageBoxW(h, L"Please enter a name.", L"DNS preset", MB_ICONWARNING); return 0; }
            if (!ValidIp(p1)) { MessageBoxW(h, L"Primary DNS is not a valid IPv4/IPv6 address.", L"DNS preset", MB_ICONWARNING); return 0; }
            if (!p2.empty() && !ValidIp(p2)) { MessageBoxW(h, L"Secondary DNS is not a valid IPv4/IPv6 address.", L"DNS preset", MB_ICONWARNING); return 0; }
            c->p = { n, p1, p2 }; c->ok = true; DestroyWindow(h);
        } else if (LOWORD(w) == IDCANCEL) DestroyWindow(h);
        return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: if (c) c->done = true; PostMessageW(NULL, WM_NULL, 0, 0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static bool EditPreset(HWND owner, Preset& p, const wchar_t* title) {
    EditCtx ctx; ctx.p = p;
    RECT r = { 0, 0, S(346), S(160) };
    DWORD st = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectEx(&r, st, FALSE, WS_EX_DLGMODALFRAME);
    RECT orc; GetWindowRect(owner, &orc);
    int ww = r.right - r.left, wh = r.bottom - r.top;
    EnableWindow(owner, FALSE);
    HWND h = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, L"DnsPresetEdit", title, st, orc.left + 30, orc.top + 60, ww, wh, owner, NULL, g_hInst, &ctx);
    ShowWindow(h, SW_SHOW);
    MSG msg;
    while (!ctx.done && GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(h, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    EnableWindow(owner, TRUE); SetActiveWindow(owner);
    if (ctx.ok) p = ctx.p;
    return ctx.ok;
}

// ------------------------------------------------------------------ settings window (modeless)
enum { IDC_OPAC = 101, IDC_OPLBL, IDC_W, IDC_WSPIN, IDC_H, IDC_HSPIN, IDC_BG, IDC_FG, IDC_ACC, IDC_FONT,
       IDC_TOP, IDC_DESK, IDC_AUTO, IDC_LIST, IDC_ADD, IDC_EDIT, IDC_DEL, IDC_UP, IDC_DOWN, IDC_CLOSE };
static bool g_initing = false;

static std::wstring FontLabel() {
    wchar_t b[160]; swprintf(b, 160, L"%ls, %dpt%ls%ls", g_cfg.font, g_cfg.fontPt, g_cfg.bold ? L", Bold" : L"", g_cfg.italic ? L", Italic" : L"");
    return b;
}

static void FillList(HWND h, int sel = -1) {
    HWND lb = GetDlgItem(h, IDC_LIST);
    SendMessageW(lb, LB_RESETCONTENT, 0, 0);
    for (auto& p : g_cfg.presets) {
        std::wstring s = p.name + L"   \u2014   " + p.d1 + (p.d2.empty() ? L"" : L", " + p.d2);
        SendMessageW(lb, LB_ADDSTRING, 0, (LPARAM)s.c_str());
    }
    if (sel >= 0 && sel < (int)g_cfg.presets.size()) SendMessageW(lb, LB_SETCURSEL, sel, 0);
    InvalidateRect(g_hMain, NULL, FALSE);
}

static bool PickColor(HWND o, COLORREF& c) {
    static COLORREF cust[16];
    CHOOSECOLORW cc = { sizeof cc }; cc.hwndOwner = o; cc.rgbResult = c; cc.lpCustColors = cust; cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (ChooseColorW(&cc)) { c = cc.rgbResult; return true; }
    return false;
}

static void PresetsChanged(HWND h, int sel) { FillList(h, sel); ClampScroll(); SaveConfig(); }

static LRESULT CALLBACK SettingsProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: {
        g_initing = true;
        auto mk = [&](const wchar_t* cls, const wchar_t* t, DWORD st, int x, int y, int ww, int hh, int id, DWORD ex = 0) {
            return CreateWindowExW(ex, cls, t, WS_CHILD | WS_VISIBLE | st, S(x), S(y), S(ww), S(hh), h, (HMENU)(INT_PTR)id, g_hInst, 0); };
        mk(L"BUTTON", L"Appearance", BS_GROUPBOX, 12, 6, 376, 248, 0);
        mk(L"STATIC", L"Opacity", 0, 24, 33, 70, 18, 0);
        HWND tb = mk(TRACKBAR_CLASSW, L"", WS_TABSTOP | TBS_HORZ | TBS_NOTICKS, 100, 28, 210, 28, IDC_OPAC);
        SendMessageW(tb, TBM_SETRANGE, TRUE, MAKELONG(20, 100)); SendMessageW(tb, TBM_SETPOS, TRUE, g_cfg.opacity);
        wchar_t b[32]; swprintf(b, 32, L"%d%%", g_cfg.opacity); mk(L"STATIC", b, SS_RIGHT, 316, 33, 60, 18, IDC_OPLBL);

        mk(L"STATIC", L"Width (px)", 0, 24, 70, 74, 18, 0);
        HWND ew = mk(L"EDIT", std::to_wstring(g_cfg.w).c_str(), WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL, 100, 66, 70, 24, IDC_W, WS_EX_CLIENTEDGE);
        HWND uw = CreateWindowExW(0, UPDOWN_CLASSW, NULL, WS_CHILD | WS_VISIBLE | UDS_ALIGNRIGHT | UDS_SETBUDDYINT | UDS_ARROWKEYS, 0, 0, 0, 0, h, (HMENU)IDC_WSPIN, g_hInst, 0);
        SendMessageW(uw, UDM_SETBUDDY, (WPARAM)ew, 0); SendMessageW(uw, UDM_SETRANGE32, 180, 900); SendMessageW(uw, UDM_SETPOS32, 0, g_cfg.w);
        mk(L"STATIC", L"Height (px)", 0, 196, 70, 74, 18, 0);
        HWND eh = mk(L"EDIT", std::to_wstring(g_cfg.h).c_str(), WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL, 276, 66, 70, 24, IDC_H, WS_EX_CLIENTEDGE);
        HWND uh = CreateWindowExW(0, UPDOWN_CLASSW, NULL, WS_CHILD | WS_VISIBLE | UDS_ALIGNRIGHT | UDS_SETBUDDYINT | UDS_ARROWKEYS, 0, 0, 0, 0, h, (HMENU)IDC_HSPIN, g_hInst, 0);
        SendMessageW(uh, UDM_SETBUDDY, (WPARAM)eh, 0); SendMessageW(uh, UDM_SETRANGE32, 120, 1400); SendMessageW(uh, UDM_SETPOS32, 0, g_cfg.h);

        mk(L"BUTTON", L"Background", WS_TABSTOP | BS_OWNERDRAW, 24, 104, 108, 28, IDC_BG);
        mk(L"BUTTON", L"Text", WS_TABSTOP | BS_OWNERDRAW, 142, 104, 108, 28, IDC_FG);
        mk(L"BUTTON", L"Accent", WS_TABSTOP | BS_OWNERDRAW, 260, 104, 108, 28, IDC_ACC);

        mk(L"STATIC", L"Font", 0, 24, 148, 70, 18, 0);
        mk(L"BUTTON", FontLabel().c_str(), WS_TABSTOP, 100, 143, 268, 28, IDC_FONT);

        mk(L"BUTTON", L"Always on top", WS_TABSTOP | BS_AUTOCHECKBOX, 24, 182, 200, 20, IDC_TOP);
        mk(L"BUTTON", L"Desktop only (stay behind all other windows)", WS_TABSTOP | BS_AUTOCHECKBOX, 24, 204, 344, 20, IDC_DESK);
        mk(L"BUTTON", L"Start with Windows (elevated, no UAC prompt)", WS_TABSTOP | BS_AUTOCHECKBOX, 24, 226, 344, 20, IDC_AUTO);
        CheckDlgButton(h, IDC_DESK, g_cfg.desktopOnly ? BST_CHECKED : BST_UNCHECKED);
        EnableWindow(GetDlgItem(h, IDC_TOP), !g_cfg.desktopOnly);
        CheckDlgButton(h, IDC_TOP, g_cfg.topmost ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(h, IDC_AUTO, AutostartEnabled() ? BST_CHECKED : BST_UNCHECKED);

        mk(L"BUTTON", L"DNS presets", BS_GROUPBOX, 12, 262, 376, 262, 0);
        mk(L"LISTBOX", L"", WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, 24, 284, 262, 190, IDC_LIST, WS_EX_CLIENTEDGE);
        mk(L"BUTTON", L"Add...", WS_TABSTOP, 296, 284, 80, 28, IDC_ADD);
        mk(L"BUTTON", L"Edit...", WS_TABSTOP, 296, 318, 80, 28, IDC_EDIT);
        mk(L"BUTTON", L"Remove", WS_TABSTOP, 296, 352, 80, 28, IDC_DEL);
        mk(L"BUTTON", L"Move up", WS_TABSTOP, 296, 386, 80, 28, IDC_UP);
        mk(L"BUTTON", L"Move down", WS_TABSTOP, 296, 420, 80, 28, IDC_DOWN);
        mk(L"STATIC", L"Tip: click a preset in the widget to apply it to all active network adapters. IPv4 and IPv6 addresses are supported.", 0, 24, 480, 352, 36, 0);
        mk(L"BUTTON", L"Close", WS_TABSTOP | BS_DEFPUSHBUTTON, 300, 534, 88, 28, IDC_CLOSE);
        SetUiFont(h); FillList(h, 0);
        g_initing = false; return 0; }

    case WM_HSCROLL:
        if ((HWND)l == GetDlgItem(h, IDC_OPAC)) {
            g_cfg.opacity = (int)SendMessageW((HWND)l, TBM_GETPOS, 0, 0);
            wchar_t b[32]; swprintf(b, 32, L"%d%%", g_cfg.opacity); SetDlgItemTextW(h, IDC_OPLBL, b);
            ApplyLive(w == 0 || LOWORD(w) == SB_ENDSCROLL);
        }
        return 0;

    case WM_DRAWITEM: {
        auto di = (DRAWITEMSTRUCT*)l; COLORREF col = di->CtlID == IDC_BG ? g_cfg.bg : di->CtlID == IDC_FG ? g_cfg.fg : g_cfg.accent;
        const wchar_t* t = di->CtlID == IDC_BG ? L"Background" : di->CtlID == IDC_FG ? L"Text" : L"Accent";
        UINT st = DFCS_BUTTONPUSH | ((di->itemState & ODS_SELECTED) ? DFCS_PUSHED : 0);
        DrawFrameControl(di->hDC, &di->rcItem, DFC_BUTTON, st);
        RECT sw = { di->rcItem.left + S(6), di->rcItem.top + S(6), di->rcItem.left + S(24), di->rcItem.bottom - S(6) };
        FillRc(di->hDC, sw, col); FrameRect(di->hDC, &sw, (HBRUSH)GetStockObject(BLACK_BRUSH));
        RECT tr = { sw.right + S(6), di->rcItem.top, di->rcItem.right - S(2), di->rcItem.bottom };
        SelectObject(di->hDC, g_fUi); SetBkMode(di->hDC, TRANSPARENT); SetTextColor(di->hDC, GetSysColor(COLOR_BTNTEXT));
        DrawTextW(di->hDC, t, -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
        if (di->itemState & ODS_FOCUS) { RECT f = di->rcItem; InflateRect(&f, -S(3), -S(3)); DrawFocusRect(di->hDC, &f); }
        return TRUE; }

    case WM_COMMAND: {
        int id = LOWORD(w), code = HIWORD(w);
        if ((id == IDC_W || id == IDC_H) && code == EN_CHANGE && !g_initing) {
            BOOL ok; int v = (int)GetDlgItemInt(h, id, &ok, FALSE);
            if (ok) {
                if (id == IDC_W && v >= 180 && v <= 900) { g_cfg.w = v; ApplyLive(); }
                if (id == IDC_H && v >= 120 && v <= 1400) { g_cfg.h = v; ApplyLive(); }
            }
            return 0;
        }
        switch (id) {
        case IDC_BG: if (PickColor(h, g_cfg.bg)) { ApplyLive(); InvalidateRect(GetDlgItem(h, id), 0, 0); } break;
        case IDC_FG: if (PickColor(h, g_cfg.fg)) { ApplyLive(); InvalidateRect(GetDlgItem(h, id), 0, 0); } break;
        case IDC_ACC: if (PickColor(h, g_cfg.accent)) { ApplyLive(); InvalidateRect(GetDlgItem(h, id), 0, 0); } break;
        case IDC_FONT: {
            LOGFONTW lf = {}; wcsncpy(lf.lfFaceName, g_cfg.font, LF_FACESIZE - 1);
            lf.lfHeight = -MulDiv(g_cfg.fontPt, 96, 72); lf.lfWeight = g_cfg.bold ? FW_BOLD : FW_NORMAL; lf.lfItalic = g_cfg.italic; lf.lfCharSet = DEFAULT_CHARSET;
            CHOOSEFONTW cf = { sizeof cf }; cf.hwndOwner = h; cf.lpLogFont = &lf; cf.Flags = CF_SCREENFONTS | CF_INITTOLOGFONTSTRUCT | CF_NOSCRIPTSEL | CF_LIMITSIZE;
            cf.nSizeMin = 6; cf.nSizeMax = 40;
            if (ChooseFontW(&cf)) {
                wcsncpy(g_cfg.font, lf.lfFaceName, LF_FACESIZE - 1); g_cfg.fontPt = std::max(6, std::min(cf.iPointSize / 10, 40));
                g_cfg.bold = lf.lfWeight >= 600; g_cfg.italic = lf.lfItalic != 0;
                SetDlgItemTextW(h, IDC_FONT, FontLabel().c_str()); ApplyLive();
            }
            break; }
        case IDC_TOP: g_cfg.topmost = IsDlgButtonChecked(h, IDC_TOP) == BST_CHECKED; ApplyLive(); break;
        case IDC_DESK:
            g_cfg.desktopOnly = IsDlgButtonChecked(h, IDC_DESK) == BST_CHECKED;
            EnableWindow(GetDlgItem(h, IDC_TOP), !g_cfg.desktopOnly);
            ApplyLive(); break;
        case IDC_AUTO: {
            bool want = IsDlgButtonChecked(h, IDC_AUTO) == BST_CHECKED;
            if (!SetAutostart(want)) {
                MessageBoxW(h, L"Could not change the startup task. Make sure the app is running as administrator.", L"Autostart", MB_ICONWARNING);
                CheckDlgButton(h, IDC_AUTO, AutostartEnabled() ? BST_CHECKED : BST_UNCHECKED);
            }
            break; }
        case IDC_LIST: if (code != LBN_DBLCLK) break;   // fallthrough on double-click
        case IDC_EDIT: {
            int s = (int)SendDlgItemMessageW(h, IDC_LIST, LB_GETCURSEL, 0, 0);
            if (s >= 0) { Preset p = g_cfg.presets[s]; if (EditPreset(h, p, L"Edit DNS preset")) { g_cfg.presets[s] = p; PresetsChanged(h, s); } }
            break; }
        case IDC_ADD: { Preset p; if (EditPreset(h, p, L"Add DNS preset")) { g_cfg.presets.push_back(p); PresetsChanged(h, (int)g_cfg.presets.size() - 1); } break; }
        case IDC_DEL: {
            int s = (int)SendDlgItemMessageW(h, IDC_LIST, LB_GETCURSEL, 0, 0);
            if (s >= 0) { g_cfg.presets.erase(g_cfg.presets.begin() + s); PresetsChanged(h, std::min(s, (int)g_cfg.presets.size() - 1)); }
            break; }
        case IDC_UP: case IDC_DOWN: {
            int s = (int)SendDlgItemMessageW(h, IDC_LIST, LB_GETCURSEL, 0, 0), d = id == IDC_UP ? -1 : 1, t = s + d;
            if (s >= 0 && t >= 0 && t < (int)g_cfg.presets.size()) { std::swap(g_cfg.presets[s], g_cfg.presets[t]); PresetsChanged(h, t); }
            break; }
        case IDC_CLOSE: case IDCANCEL: DestroyWindow(h); break;
        }
        return 0; }

    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: g_hSettings = NULL; return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static void OpenSettings() {
    if (g_hSettings) { ShowWindow(g_hSettings, SW_RESTORE); SetForegroundWindow(g_hSettings); return; }
    RECT r = { 0, 0, S(400), S(574) };
    DWORD st = WS_CAPTION | WS_SYSMENU | WS_POPUP;
    AdjustWindowRectEx(&r, st, FALSE, WS_EX_CONTROLPARENT);
    RECT mr; GetWindowRect(g_hMain, &mr);
    int ww = r.right - r.left, wh = r.bottom - r.top;
    HMONITOR mon = MonitorFromWindow(g_hMain, MONITOR_DEFAULTTONEAREST); MONITORINFO mi = { sizeof mi }; GetMonitorInfoW(mon, &mi);
    int x = mr.left - ww - S(10); if (x < mi.rcWork.left) x = mr.right + S(10);
    if (x + ww > mi.rcWork.right) x = mi.rcWork.right - ww;
    int y = std::max((int)mi.rcWork.top, std::min((int)mr.top, (int)mi.rcWork.bottom - wh));
    g_hSettings = CreateWindowExW(WS_EX_CONTROLPARENT | WS_EX_TOPMOST, L"DnsWidgetSettings", L"DNS Widget Settings", st, x, y, ww, wh, g_hMain, NULL, g_hInst, NULL);
    ShowWindow(g_hSettings, SW_SHOW);
}

// ------------------------------------------------------------------ main window
static void ShowContextMenu(HWND h, int x, int y) {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, 1, L"Settings...");
    AppendMenuW(m, MF_STRING, 2, L"Refresh");
    AppendMenuW(m, MF_STRING | (g_cfg.topmost ? MF_CHECKED : 0) | (g_cfg.desktopOnly ? MF_GRAYED : 0), 3, L"Always on top");
    AppendMenuW(m, MF_STRING | (g_cfg.desktopOnly ? MF_CHECKED : 0), 5, L"Desktop only");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, 4, L"Exit");
    POINT p = { x, y }; ClientToScreen(h, &p);
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, h, NULL);
    DestroyMenu(m);
    if (cmd == 1) OpenSettings();
    else if (cmd == 2) { RefreshCurrent(); InvalidateRect(h, NULL, FALSE); }
    else if (cmd == 3) { g_cfg.topmost = !g_cfg.topmost; ApplyLive(); if (g_hSettings) CheckDlgButton(g_hSettings, IDC_TOP, g_cfg.topmost ? BST_CHECKED : BST_UNCHECKED); }
    else if (cmd == 5) {
        g_cfg.desktopOnly = !g_cfg.desktopOnly; ApplyLive();
        if (g_hSettings) { CheckDlgButton(g_hSettings, IDC_DESK, g_cfg.desktopOnly ? BST_CHECKED : BST_UNCHECKED); EnableWindow(GetDlgItem(g_hSettings, IDC_TOP), !g_cfg.desktopOnly); }
    }
    else if (cmd == 4) DestroyWindow(h);
}

static LRESULT CALLBACK MainProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_PAINT: DoPaint(h); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_WINDOWPOSCHANGING:
        if (g_cfg.desktopOnly) {                  // never let the widget rise above normal windows
            WINDOWPOS* wp = (WINDOWPOS*)l; HWND a = DesktopAnchor();
            if (a && a != h) { wp->hwndInsertAfter = a; wp->flags &= ~SWP_NOZORDER; }
        }
        break;
    case WM_MOUSEACTIVATE:
        if (g_cfg.desktopOnly) return MA_NOACTIVATE;   // clicking the widget must not raise it
        break;
    case WM_SIZE: UpdateRegion(); ClampScroll(); return 0;
    case WM_TIMER:
        if (w == TMR_REFRESH) { if (!g_busy && RefreshCurrent()) InvalidateRect(h, NULL, FALSE); }
        else if (w == TMR_ZORDER) EnforceDesktopZ();
        else if (w == TMR_MSG) { KillTimer(h, TMR_MSG); g_msg.clear(); InvalidateRect(h, NULL, FALSE); }
        return 0;
    case WM_MOUSEMOVE: {
        int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
        int r = HitRow(x, y), b = HitBtn(x, y);
        if (r != g_hoverRow || b != g_hoverBtn) { g_hoverRow = r; g_hoverBtn = b; InvalidateRect(h, NULL, FALSE); }
        if (!g_tracking) { TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, h, 0 }; TrackMouseEvent(&t); g_tracking = true; }
        return 0; }
    case WM_MOUSELEAVE: g_tracking = false; g_hoverRow = -1; g_hoverBtn = 0; InvalidateRect(h, NULL, FALSE); return 0;
    case WM_SETCURSOR:
        if (LOWORD(l) == HTCLIENT && (g_hoverBtn || (g_hoverRow >= 0 && !g_busy))) { SetCursor(LoadCursorW(NULL, IDC_HAND)); return TRUE; }
        break;
    case WM_MOUSEWHEEL:
        g_scroll -= GET_WHEEL_DELTA_WPARAM(w) * RowH() / 2 / WHEEL_DELTA; ClampScroll(); InvalidateRect(h, NULL, FALSE); return 0;
    case WM_LBUTTONDOWN: {
        int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
        int b = HitBtn(x, y);
        if (b == 1) { OpenSettings(); return 0; }
        if (b == 2) { DestroyWindow(h); return 0; }
        if (y < HeaderH()) { ReleaseCapture(); SendMessageW(h, WM_NCLBUTTONDOWN, HTCAPTION, 0); return 0; }
        int r = HitRow(x, y);
        if (r >= 0) StartApply(r);
        return 0; }
    case WM_RBUTTONUP: ShowContextMenu(h, GET_X_LPARAM(l), GET_Y_LPARAM(l)); return 0;
    case WM_EXITSIZEMOVE: { RECT r; GetWindowRect(h, &r); g_cfg.x = r.left; g_cfg.y = r.top; g_cfg.hasPos = true; SaveConfig(); return 0; }
    case WM_APPLY_DONE: {
        g_busy = false; RefreshCurrent();
        int ok = (int)w, tot = (int)l;
        if (tot == 0) ShowMsg(L"No active network adapter found");
        else if (ok == 0) ShowMsg(L"Failed - run as administrator");
        else ShowMsg(ok == tot ? L"DNS updated" : L"DNS updated (some adapters failed)", 2500);
        return 0; }
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    g_hInst = hInst;
    HANDLE mtx = CreateMutexW(NULL, TRUE, L"Local\\DnsWidgetSingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    SetProcessDPIAware();
    HDC sdc = GetDC(NULL); g_dpi = GetDeviceCaps(sdc, LOGPIXELSY); ReleaseDC(NULL, sdc);
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_BAR_CLASSES | ICC_UPDOWN_CLASS | ICC_STANDARD_CLASSES }; InitCommonControlsEx(&icc);
    WSADATA wsa; WSAStartup(MAKEWORD(2, 2), &wsa);

    InitIniPath(); LoadConfig();
    g_fUi = MkFont(L"Segoe UI", 9, false, false);
    RebuildFonts();

    WNDCLASSEXW wc = { sizeof wc }; wc.hInstance = hInst; wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpfnWndProc = MainProc; wc.lpszClassName = L"DnsWidgetMain"; RegisterClassExW(&wc);
    wc.lpfnWndProc = SettingsProc; wc.lpszClassName = L"DnsWidgetSettings"; wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1); RegisterClassExW(&wc);
    wc.lpfnWndProc = EditProc; wc.lpszClassName = L"DnsPresetEdit"; RegisterClassExW(&wc);

    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int W = S(g_cfg.w), H = S(g_cfg.h), x = wa.right - W - S(24), y = wa.top + S(24);
    if (g_cfg.hasPos) {
        int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN), vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        if (g_cfg.x > vx - W + S(60) && g_cfg.x < vx + vw - S(60) && g_cfg.y >= vy && g_cfg.y < vy + vh - S(40)) { x = g_cfg.x; y = g_cfg.y; }
    }
    g_hMain = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | ((g_cfg.topmost && !g_cfg.desktopOnly) ? WS_EX_TOPMOST : 0), L"DnsWidgetMain", L"DNS Switcher",
                              WS_POPUP, x, y, W, H, NULL, NULL, hInst, NULL);
    SetLayeredWindowAttributes(g_hMain, 0, (BYTE)(g_cfg.opacity * 255 / 100), LWA_ALPHA);
    UpdateRegion(); RefreshCurrent();
    SetTimer(g_hMain, TMR_REFRESH, 10000, NULL);
    SetTimer(g_hMain, TMR_ZORDER, 1000, NULL);
    ShowWindow(g_hMain, SW_SHOWNOACTIVATE); EnforceDesktopZ(); UpdateWindow(g_hMain);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (g_hSettings && IsDialogMessageW(g_hSettings, &msg)) continue;
        TranslateMessage(&msg); DispatchMessageW(&msg);
    }
    SaveConfig();
    WSACleanup(); CloseHandle(mtx);
    return 0;
}
