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
#include <map>
using std::min;
using std::max;
#include <gdiplus.h>

#ifdef _MSC_VER
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "gdiplus.lib")
#endif

// ------------------------------------------------------------------ types
struct Preset { std::wstring name, d1, d2; };

struct Config {
    int w = 280, h = 340;
    int opacity = 92;                       // percent 20..100
    int x = 0, y = 0; bool hasPos = false;
    bool dark = true;
    COLORREF bgD = RGB(30, 32, 40), fgD = RGB(236, 238, 244), bgL = RGB(246, 247, 251), fgL = RGB(28, 30, 38);
    COLORREF accent = RGB(0, 132, 255);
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
static const UINT_PTR TMR_REP = 1, TMR_SMSG = 2;     // timers of the settings window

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
    g_cfg.dark = RI(L"Dark", 1) != 0;
    g_cfg.bgD = (COLORREF)RI(L"BgDark", RI(L"Bg", (int)RGB(30, 32, 40)));
    g_cfg.fgD = (COLORREF)RI(L"FgDark", RI(L"Fg", (int)RGB(236, 238, 244)));
    g_cfg.bgL = (COLORREF)RI(L"BgLight", (int)RGB(246, 247, 251));
    g_cfg.fgL = (COLORREF)RI(L"FgLight", (int)RGB(28, 30, 38));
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
    WI(L"Dark", g_cfg.dark); WI(L"BgDark", (int)g_cfg.bgD); WI(L"FgDark", (int)g_cfg.fgD); WI(L"BgLight", (int)g_cfg.bgL); WI(L"FgLight", (int)g_cfg.fgL); WI(L"Accent", (int)g_cfg.accent);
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

static RECT BtnRectAt(int W, int hh, int i) {   // 0 = gear, 1 = close
    int sz = S(26), top = (hh - sz) / 2, right = W - S(8);
    int left = i == 1 ? right - sz : right - 2 * sz - S(2);
    return { left, top, left + sz, top + sz };
}
static RECT BtnRect(int i) { RECT c; GetClientRect(g_hMain, &c); return BtnRectAt(c.right, HeaderH(), i); }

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

// ------------------------------------------------------------------ theme + shared drawing
struct Theme { COLORREF bg, fg, ac, dim, hdr, line, border; };

static Theme TH() {
    Theme t;
    t.bg = g_cfg.dark ? g_cfg.bgD : g_cfg.bgL;
    t.fg = g_cfg.dark ? g_cfg.fgD : g_cfg.fgL;
    t.ac = g_cfg.accent;
    t.dim = Mix(t.fg, t.bg, 42);
    t.hdr = Mix(t.bg, t.fg, 6);
    t.line = Mix(t.bg, t.fg, 14);
    t.border = Mix(t.bg, t.fg, 22);
    return t;
}

static ULONG_PTR g_gdipToken = 0;

static void DrawTxt(HDC dc, HFONT f, COLORREF c, const std::wstring& s, RECT r, UINT fl) {
    SelectObject(dc, f); SetTextColor(dc, c); SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, s.c_str(), -1, &r, fl | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
}
static void FillRc(HDC dc, const RECT& r, COLORREF c) { HBRUSH b = CreateSolidBrush(c); FillRect(dc, &r, b); DeleteObject(b); }

// ---- anti-aliased shapes (GDI+)
static Gdiplus::Color GC(COLORREF c, BYTE a = 255) { return Gdiplus::Color(a, GetRValue(c), GetGValue(c), GetBValue(c)); }

static void RRPath(Gdiplus::GraphicsPath& p, float x, float y, float w, float h, float d) {
    d = std::min(d, std::min(w, h));
    if (d < 1.0f) { p.AddRectangle(Gdiplus::RectF(x, y, w, h)); return; }
    p.AddArc(x, y, d, d, 180, 90);
    p.AddArc(x + w - d, y, d, d, 270, 90);
    p.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    p.AddArc(x, y + h - d, d, d, 90, 90);
    p.CloseFigure();
}

static void RoundBox(HDC dc, RECT r, COLORREF fill, int rad, bool border = false, COLORREF bc = 0) {
    Gdiplus::Graphics g(dc); g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    float x = (float)r.left, y = (float)r.top, w = (float)(r.right - r.left), h = (float)(r.bottom - r.top);
    Gdiplus::GraphicsPath p; RRPath(p, x, y, w, h, (float)rad);
    Gdiplus::SolidBrush b(GC(fill)); g.FillPath(&b, &p);
    if (border) {
        Gdiplus::GraphicsPath q; RRPath(q, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, (float)rad - 1.0f);
        Gdiplus::Pen pen(GC(bc), 1.0f); g.DrawPath(&pen, &q);
    }
}

static void Dot(HDC dc, float cx, float cy, float rad, COLORREF fill, bool border = false, COLORREF bc = 0, float bw = 1.0f) {
    Gdiplus::Graphics g(dc); g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::SolidBrush b(GC(fill)); g.FillEllipse(&b, cx - rad, cy - rad, rad * 2, rad * 2);
    if (border) { Gdiplus::Pen pen(GC(bc), bw); g.DrawEllipse(&pen, cx - rad, cy - rad, rad * 2, rad * 2); }
}

static void DrawPill(HDC dc, RECT r, const std::wstring& text, HFONT f, bool hover, bool primary, bool enabled, const Theme& t) {
    COLORREF fill = primary ? (hover && enabled ? Mix(t.ac, RGB(255, 255, 255), 12) : t.ac) : Mix(t.bg, t.fg, enabled && hover ? 20 : 11);
    RoundBox(dc, r, fill, S(10));
    COLORREF tc = !enabled ? Mix(t.fg, t.bg, 70) : primary ? RGB(255, 255, 255) : t.fg;
    DrawTxt(dc, f, tc, text, r, DT_CENTER | DT_VCENTER);
}

static void DrawSwitch(HDC dc, RECT r, bool on, bool enabled, const Theme& t) {
    COLORREF tr = on ? t.ac : Mix(t.bg, t.fg, 24);
    if (!enabled) tr = Mix(tr, t.bg, 55);
    RoundBox(dc, r, tr, r.bottom - r.top);
    float d = (float)(r.bottom - r.top - S(6));
    float cx = on ? r.right - S(3) - d / 2 : r.left + S(3) + d / 2;
    COLORREF kc = enabled ? RGB(255, 255, 255) : Mix(RGB(255, 255, 255), t.bg, 50);
    Dot(dc, cx, (r.top + r.bottom) / 2.0f, d / 2, kc);
}

static void DrawIconBtn(HDC dc, RECT b, const wchar_t* glyph, bool hover, bool close, const Theme& t) {
    if (hover) RoundBox(dc, b, close ? RGB(200, 50, 50) : Mix(t.bg, t.fg, 20), S(8));
    DrawTxt(dc, g_fSym, (close && hover) ? RGB(255, 255, 255) : t.fg, glyph, b, DT_CENTER | DT_VCENTER);
}

static void DrawHeaderBar(HDC dc, int W, int hh, const Theme& t, const std::wstring& title, const std::wstring& sub, COLORREF subCol, int limit) {
    RECT hr = { 0, 0, W, hh }; FillRc(dc, hr, t.hdr);
    RECT ln = { 0, hh - 1, W, hh }; FillRc(dc, ln, t.line);
    RECT tr = { S(14), S(8), limit - S(4), S(8) + g_lineH };
    DrawTxt(dc, g_fTitle, t.fg, title, tr, DT_LEFT | DT_TOP);
    RECT sr = { S(14), tr.bottom, limit - S(4), tr.bottom + g_smallH };
    DrawTxt(dc, g_fSmall, subCol, sub, sr, DT_LEFT | DT_TOP);
}

static void DrawBorder(HDC dc, int W, int H, const Theme& t) {
    Gdiplus::Graphics g(dc); g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::GraphicsPath p; RRPath(p, 0.5f, 0.5f, (float)W - 1.0f, (float)H - 1.0f, (float)S(14));
    Gdiplus::Pen pen(GC(t.border), 1.0f); g.DrawPath(&pen, &p);
}

// ---- per-pixel-alpha window surface: rounded corners with smooth (anti-aliased) edges
static const std::vector<BYTE>& GetMask(int W, int H, int rad) {
    static std::map<unsigned long long, std::vector<BYTE>> cache;
    unsigned long long key = ((unsigned long long)W << 40) | ((unsigned long long)H << 16) | (unsigned)rad;
    auto it = cache.find(key); if (it != cache.end()) return it->second;
    if (cache.size() > 24) cache.clear();
    std::vector<BYTE>& m = cache[key]; m.assign((size_t)W * H, 255);
    Gdiplus::Bitmap bmp(W, H, PixelFormat32bppARGB);
    { Gdiplus::Graphics g(&bmp); g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias); g.Clear(Gdiplus::Color(0, 0, 0, 0));
      Gdiplus::GraphicsPath p; RRPath(p, 0, 0, (float)W, (float)H, (float)rad);
      Gdiplus::SolidBrush b(Gdiplus::Color(255, 255, 255, 255)); g.FillPath(&b, &p); }
    Gdiplus::BitmapData bd; Gdiplus::Rect rc(0, 0, W, H);
    if (bmp.LockBits(&rc, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &bd) == Gdiplus::Ok) {
        for (int y = 0; y < H; y++) { const BYTE* row = (const BYTE*)bd.Scan0 + (size_t)y * bd.Stride; for (int x = 0; x < W; x++) m[(size_t)y * W + x] = row[x * 4 + 3]; }
        bmp.UnlockBits(&bd);
    }
    return m;
}

// double-buffered paint; on destruction the frame is pushed with UpdateLayeredWindow
struct BufPaint {
    HWND h; PAINTSTRUCT ps; HDC dc = NULL; HBITMAP bm = NULL; HGDIOBJ old = NULL; void* bits = NULL; int W = 0, H = 0, opa;
    BufPaint(HWND hw, int opacity255) : h(hw), opa(opacity255) {
        BeginPaint(h, &ps); RECT rc; GetClientRect(h, &rc); W = rc.right; H = rc.bottom;
        if (W <= 0 || H <= 0) return;
        HDC scr = GetDC(NULL); dc = CreateCompatibleDC(scr);
        BITMAPINFO bi = {}; bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H;
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
        bm = CreateDIBSection(scr, &bi, DIB_RGB_COLORS, &bits, NULL, 0); ReleaseDC(NULL, scr);
        old = SelectObject(dc, bm);
    }
    ~BufPaint() {
        if (dc && bits) {
            const std::vector<BYTE>& mk = GetMask(W, H, S(14));
            DWORD* px = (DWORD*)bits; size_t n = (size_t)W * H;
            for (size_t i = 0; i < n; i++) {
                unsigned a = mk[i] * opa / 255; DWORD c = px[i];
                unsigned r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
                px[i] = (a << 24) | ((r * a / 255) << 16) | ((g * a / 255) << 8) | (b * a / 255);
            }
            POINT src = { 0, 0 }; SIZE sz = { W, H }; BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
            HDC scr = GetDC(NULL); UpdateLayeredWindow(h, scr, NULL, &sz, dc, &src, 0, &bf, ULW_ALPHA); ReleaseDC(NULL, scr);
        }
        if (dc) { SelectObject(dc, old); DeleteObject(bm); DeleteDC(dc); }
        EndPaint(h, &ps);
    }
};

// ------------------------------------------------------------------ widget painting
static std::wstring StatusText() {
    if (!g_msg.empty()) return g_msg;
    if (g_curDns.empty()) return L"No active network";
    std::wstring s = L"DNS: " + g_curDns[0];
    if (g_curDns.size() > 1) s += L", " + g_curDns[1];
    return s;
}

static void DoPaint(HWND h) {
    BufPaint bp(h, g_cfg.opacity * 255 / 100); if (!bp.dc) return; HDC dc = bp.dc; int W = bp.W, H = bp.H;
    Theme t = TH();
    RECT rc = { 0, 0, W, H }; FillRc(dc, rc, t.bg);
    int hh = HeaderH(), rh = RowH();
    RECT gb = BtnRect(0);
    DrawHeaderBar(dc, W, hh, t, L"DNS Switcher", StatusText(), g_busy ? t.ac : t.dim, gb.left);
    DrawIconBtn(dc, BtnRect(0), L"\u2699", g_hoverBtn == 1, false, t);
    DrawIconBtn(dc, BtnRect(1), L"\u2715", g_hoverBtn == 2, true, t);

    int save = SaveDC(dc); IntersectClipRect(dc, 0, hh, W, H);
    int active = ActiveRow();
    for (int i = 0; i < RowCount(); i++) {
        int top = hh + i * rh - g_scroll;
        if (top + rh < hh || top > H) continue;
        RECT row = { S(6), top + S(2), W - S(6), top + rh - S(2) };
        bool isActive = i == active;
        if (isActive) RoundBox(dc, row, Mix(t.bg, t.ac, 22), S(10));
        else if (i == g_hoverRow && !g_busy) RoundBox(dc, row, Mix(t.bg, t.fg, 9), S(10));
        if (isActive) { RECT bar = { row.left + S(3), row.top + S(8), row.left + S(6), row.bottom - S(8) }; RoundBox(dc, bar, t.ac, S(3)); }
        bool isAuto = i >= (int)g_cfg.presets.size();
        std::wstring nm = isAuto ? L"Automatic (DHCP)" : g_cfg.presets[i].name;
        std::wstring ad = isAuto ? L"Obtain DNS from router" : g_cfg.presets[i].d1 + (g_cfg.presets[i].d2.empty() ? L"" : L"  \u00B7  " + g_cfg.presets[i].d2);
        RECT nr = { row.left + S(14), row.top + S(6), row.right - S(30), row.top + S(6) + g_lineH };
        RECT ar = { nr.left, nr.bottom, nr.right, nr.bottom + g_smallH };
        DrawTxt(dc, g_fMain, t.fg, nm, nr, DT_LEFT | DT_TOP);
        DrawTxt(dc, g_fSmall, t.dim, ad, ar, DT_LEFT | DT_TOP);
        if (isActive) { RECT ck = { row.right - S(30), row.top, row.right - S(6), row.bottom }; DrawTxt(dc, g_fSym, t.ac, L"\u2713", ck, DT_CENTER | DT_VCENTER); }
    }
    int ms = MaxScroll();
    if (ms > 0) {
        int viewH = H - hh, total = RowCount() * rh + S(8);
        int th = std::max((int)S(20), viewH * viewH / total);
        int ty = hh + (int)((long long)(viewH - th) * g_scroll / ms);
        RECT r = { W - S(5), ty, W - S(2), ty + th }; RoundBox(dc, r, Mix(t.bg, t.fg, 30), S(3));
    }
    RestoreDC(dc, save);
    DrawBorder(dc, W, H, t);
}

// ------------------------------------------------------------------ desktop-only z-order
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
        if (w == a) return;
    SetWindowPos(g_hMain, a, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

static void SettingsRelayout();   // defined below

static void UpdateRegion() { InvalidateRect(g_hMain, NULL, FALSE); }

static void ApplyLive(bool save = true) {
    RebuildFonts();
    bool top = g_cfg.topmost && !g_cfg.desktopOnly;
    SetWindowPos(g_hMain, top ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, S(g_cfg.w), S(g_cfg.h), SWP_NOMOVE | SWP_NOACTIVATE);
    EnforceDesktopZ();
    UpdateRegion(); ClampScroll();
    InvalidateRect(g_hMain, NULL, FALSE);
    SettingsRelayout();
    if (save) SaveConfig();
}

// ------------------------------------------------------------------ preset edit dialog (modal, custom drawn, own text fields)
struct EditCtx {
    Preset p; std::wstring title, err; bool ok = false, done = false;
    std::wstring tx[3]; int caret[3] = {}, anc[3] = {}, scr[3] = {}; int focus = 0; bool blink = true, drag = false;
    RECT lab[3], box[3], errR, okR, cancR; int W = 0, H = 0, hh = 0, hover = 0;
};
static const wchar_t* EDIT_LABELS[3] = { L"Name", L"Primary DNS", L"Secondary DNS (optional)" };

static void EditLayout(EditCtx& c) {
    c.W = S(360); c.hh = HeaderH();
    int pad = S(16), y = c.hh + S(12), boxH = g_lineH + S(14);
    for (int i = 0; i < 3; i++) {
        c.lab[i] = { pad, y, c.W - pad, y + g_smallH }; y += g_smallH + S(4);
        c.box[i] = { pad, y, c.W - pad, y + boxH }; y += boxH + S(10);
    }
    c.errR = { pad, y, c.W - pad, y + g_smallH }; y += g_smallH + S(10);
    int bh = g_lineH + S(14), bw = S(90);
    c.okR = { c.W - pad - bw, y, c.W - pad, y + bh };
    c.cancR = { c.W - pad - 2 * bw - S(8), y, c.W - pad - bw - S(8), y + bh };
    c.H = y + bh + S(16);
}

static std::wstring Trim(const std::wstring& s) {
    size_t i = s.find_first_not_of(L" \t"), j = s.find_last_not_of(L" \t");
    return i == std::wstring::npos ? std::wstring() : s.substr(i, j - i + 1);
}

static int TextW(const std::wstring& s, int n) {
    static HDC mdc = CreateCompatibleDC(NULL);
    SelectObject(mdc, g_fMain); SIZE z = {}; if (n > 0) GetTextExtentPoint32W(mdc, s.c_str(), n, &z); return z.cx;
}
static RECT InnerRect(const EditCtx& c, int i) { RECT b = c.box[i]; return { b.left + S(10), b.top + S(7), b.right - S(10), b.top + S(7) + g_lineH }; }

static void EdEnsure(EditCtx& c, int i) {
    RECT in = InnerRect(c, i); int iw = in.right - in.left;
    int cx = TextW(c.tx[i], c.caret[i]), tw = TextW(c.tx[i], (int)c.tx[i].size());
    if (tw <= iw) { c.scr[i] = 0; return; }
    if (cx - c.scr[i] > iw - 2) c.scr[i] = cx - iw + 2;
    if (cx - c.scr[i] < 0) c.scr[i] = cx;
}
static void EdTouch(HWND h, EditCtx& c) { c.blink = true; SetTimer(h, 1, 530, NULL); EdEnsure(c, c.focus); InvalidateRect(h, NULL, FALSE); }
static bool EdHasSel(EditCtx& c, int i) { return c.caret[i] != c.anc[i]; }
static void EdDelSel(EditCtx& c, int i) {
    int a = std::min(c.caret[i], c.anc[i]), b = std::max(c.caret[i], c.anc[i]);
    c.tx[i].erase(a, b - a); c.caret[i] = c.anc[i] = a;
}
static void EdInsert(EditCtx& c, int i, const std::wstring& s) {
    if (EdHasSel(c, i)) EdDelSel(c, i);
    c.tx[i].insert(c.caret[i], s); c.caret[i] += (int)s.size(); c.anc[i] = c.caret[i];
}
static int EdPos(EditCtx& c, int i, int x) {
    RECT in = InnerRect(c, i); int rel = x - in.left + c.scr[i], n = (int)c.tx[i].size();
    for (int k = 0; k < n; k++) if (rel < (TextW(c.tx[i], k) + TextW(c.tx[i], k + 1)) / 2) return k;
    return n;
}
static std::wstring EdSel(EditCtx& c, int i) {
    int a = std::min(c.caret[i], c.anc[i]), b = std::max(c.caret[i], c.anc[i]); return c.tx[i].substr(a, b - a);
}
static void ClipSet(HWND h, const std::wstring& s) {
    if (!OpenClipboard(h)) return; EmptyClipboard();
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (s.size() + 1) * 2);
    if (g) { memcpy(GlobalLock(g), s.c_str(), (s.size() + 1) * 2); GlobalUnlock(g); SetClipboardData(CF_UNICODETEXT, g); }
    CloseClipboard();
}
static std::wstring ClipGet(HWND h) {
    std::wstring r; if (!OpenClipboard(h)) return r;
    HANDLE g = GetClipboardData(CF_UNICODETEXT);
    if (g) { const wchar_t* p = (const wchar_t*)GlobalLock(g); if (p) { for (; *p && *p != L'\r' && *p != L'\n'; p++) r += *p; GlobalUnlock(g); } }
    CloseClipboard(); return r;
}

static void EditTryOk(HWND h, EditCtx* c) {
    std::wstring v[3]; for (int i = 0; i < 3; i++) v[i] = Trim(c->tx[i]);
    int bad = -1; std::wstring err;
    if (v[0].empty()) { bad = 0; err = L"Please enter a name."; }
    else if (!ValidIp(v[1])) { bad = 1; err = L"Primary DNS is not a valid IPv4/IPv6 address."; }
    else if (!v[2].empty() && !ValidIp(v[2])) { bad = 2; err = L"Secondary DNS is not a valid IPv4/IPv6 address."; }
    if (bad >= 0) { c->err = err; c->focus = bad; EdTouch(h, *c); return; }
    c->p = { v[0], v[1], v[2] }; c->ok = true; DestroyWindow(h);
}

static void EdSetFocus(EditCtx& c, int i, bool selAll) {
    c.focus = i; if (selAll) { c.anc[i] = 0; c.caret[i] = (int)c.tx[i].size(); }
}

static LRESULT CALLBACK EditProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    EditCtx* c = (EditCtx*)GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (m) {
    case WM_NCCREATE: SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams); return TRUE;
    case WM_CREATE: SetTimer(h, 1, 530, NULL); return 0;
    case WM_TIMER: c->blink = !c->blink; InvalidateRect(h, NULL, FALSE); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: InvalidateRect(h, NULL, FALSE); return 0;
    case WM_PAINT: {
        BufPaint bp(h, 255); if (!bp.dc) return 0; HDC dc = bp.dc; Theme t = TH();
        RECT rc = { 0, 0, bp.W, bp.H }; FillRc(dc, rc, t.bg);
        RECT cb = BtnRectAt(bp.W, c->hh, 1);
        DrawHeaderBar(dc, bp.W, c->hh, t, c->title, L"IPv4 or IPv6 addresses", t.dim, cb.left);
        DrawIconBtn(dc, cb, L"\u2715", c->hover == 3, true, t);
        for (int i = 0; i < 3; i++) {
            DrawTxt(dc, g_fSmall, t.dim, EDIT_LABELS[i], c->lab[i], DT_LEFT | DT_TOP);
            RoundBox(dc, c->box[i], Mix(t.bg, t.fg, 8), S(10), true, c->focus == i ? t.ac : t.border);
            RECT in = InnerRect(*c, i); int sv = SaveDC(dc); IntersectClipRect(dc, in.left, in.top - S(3), in.right, in.bottom + S(3));
            int x0 = in.left - c->scr[i];
            if (EdHasSel(*c, i)) {
                int a = std::min(c->caret[i], c->anc[i]), b = std::max(c->caret[i], c->anc[i]);
                RECT sr = { x0 + TextW(c->tx[i], a), in.top - S(1), x0 + TextW(c->tx[i], b), in.bottom + S(1) };
                FillRc(dc, sr, Mix(t.bg, t.ac, 45));
            }
            SelectObject(dc, g_fMain); SetTextColor(dc, t.fg); SetBkMode(dc, TRANSPARENT);
            TextOutW(dc, x0, in.top, c->tx[i].c_str(), (int)c->tx[i].size());
            if (c->focus == i && c->blink && !EdHasSel(*c, i)) {
                RECT cr = { x0 + TextW(c->tx[i], c->caret[i]), in.top, x0 + TextW(c->tx[i], c->caret[i]) + std::max(1, (int)S(1)), in.bottom };
                FillRc(dc, cr, t.fg);
            }
            RestoreDC(dc, sv);
        }
        DrawTxt(dc, g_fSmall, RGB(232, 90, 90), c->err, c->errR, DT_LEFT | DT_TOP);
        DrawPill(dc, c->cancR, L"Cancel", g_fMain, c->hover == 2, false, true, t);
        DrawPill(dc, c->okR, L"Save", g_fMain, c->hover == 1, true, true, t);
        DrawBorder(dc, bp.W, bp.H, t);
        return 0; }
    case WM_MOUSEMOVE: {
        POINT p = { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
        if (c->drag) { c->caret[c->focus] = EdPos(*c, c->focus, p.x); EdTouch(h, *c); return 0; }
        RECT cb = BtnRectAt(c->W, c->hh, 1);
        int hv = PtInRect(&c->okR, p) ? 1 : PtInRect(&c->cancR, p) ? 2 : PtInRect(&cb, p) ? 3 : 0;
        if (hv != c->hover) { c->hover = hv; InvalidateRect(h, NULL, FALSE); }
        TRACKMOUSEEVENT te = { sizeof te, TME_LEAVE, h, 0 }; TrackMouseEvent(&te);
        return 0; }
    case WM_MOUSELEAVE: c->hover = 0; InvalidateRect(h, NULL, FALSE); return 0;
    case WM_SETCURSOR:
        if (LOWORD(l) == HTCLIENT) {
            POINT p; GetCursorPos(&p); ScreenToClient(h, &p);
            if (c->hover) { SetCursor(LoadCursorW(NULL, IDC_HAND)); return TRUE; }
            for (int i = 0; i < 3; i++) if (PtInRect(&c->box[i], p)) { SetCursor(LoadCursorW(NULL, IDC_IBEAM)); return TRUE; }
        }
        break;
    case WM_LBUTTONDBLCLK: case WM_LBUTTONDOWN: {
        POINT p = { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
        if (c->hover == 1) { EditTryOk(h, c); return 0; }
        if (c->hover == 2 || c->hover == 3) { DestroyWindow(h); return 0; }
        for (int i = 0; i < 3; i++) if (PtInRect(&c->box[i], p)) {
            c->focus = i;
            if (m == WM_LBUTTONDBLCLK) { c->anc[i] = 0; c->caret[i] = (int)c->tx[i].size(); }
            else { c->caret[i] = c->anc[i] = EdPos(*c, i, p.x); c->drag = true; SetCapture(h); }
            EdTouch(h, *c); return 0;
        }
        if (p.y < c->hh) { ReleaseCapture(); SendMessageW(h, WM_NCLBUTTONDOWN, HTCAPTION, 0); }
        return 0; }
    case WM_LBUTTONUP: if (c->drag) { c->drag = false; ReleaseCapture(); } return 0;
    case WM_KEYDOWN: {
        int i = c->focus; bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0, shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        int n = (int)c->tx[i].size();
        switch (w) {
        case VK_RETURN: EditTryOk(h, c); return 0;
        case VK_ESCAPE: DestroyWindow(h); return 0;
        case VK_TAB: EdSetFocus(*c, (i + (shift ? 2 : 1)) % 3, true); break;
        case VK_LEFT: case VK_RIGHT: {
            int d = w == VK_LEFT ? -1 : 1;
            if (!shift && EdHasSel(*c, i)) c->caret[i] = c->anc[i] = d < 0 ? std::min(c->caret[i], c->anc[i]) : std::max(c->caret[i], c->anc[i]);
            else { c->caret[i] = std::max(0, std::min(n, c->caret[i] + d)); if (!shift) c->anc[i] = c->caret[i]; }
            break; }
        case VK_HOME: c->caret[i] = 0; if (!shift) c->anc[i] = 0; break;
        case VK_END: c->caret[i] = n; if (!shift) c->anc[i] = n; break;
        case VK_BACK: if (EdHasSel(*c, i)) EdDelSel(*c, i); else if (c->caret[i] > 0) { c->tx[i].erase(c->caret[i] - 1, 1); c->caret[i]--; c->anc[i] = c->caret[i]; } c->err.clear(); break;
        case VK_DELETE: if (EdHasSel(*c, i)) EdDelSel(*c, i); else if (c->caret[i] < n) c->tx[i].erase(c->caret[i], 1); c->err.clear(); break;
        case 'A': if (ctrl) { c->anc[i] = 0; c->caret[i] = n; } break;
        case 'C': if (ctrl && EdHasSel(*c, i)) ClipSet(h, EdSel(*c, i)); break;
        case 'X': if (ctrl && EdHasSel(*c, i)) { ClipSet(h, EdSel(*c, i)); EdDelSel(*c, i); c->err.clear(); } break;
        case 'V': if (ctrl) { EdInsert(*c, i, ClipGet(h)); c->err.clear(); } break;
        default: return 0;
        }
        EdTouch(h, *c); return 0; }
    case WM_CHAR:
        if (w >= 32 && w != 127) { EdInsert(*c, c->focus, std::wstring(1, (wchar_t)w)); c->err.clear(); EdTouch(h, *c); }
        return 0;
    case WM_DESTROY: if (c) c->done = true; PostMessageW(NULL, WM_NULL, 0, 0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static bool EditPreset(HWND owner, Preset& p, const wchar_t* title) {
    EditCtx ctx; ctx.p = p; ctx.title = title; EditLayout(ctx);
    ctx.tx[0] = p.name; ctx.tx[1] = p.d1; ctx.tx[2] = p.d2; EdSetFocus(ctx, 0, true);
    RECT orc; GetWindowRect(owner, &orc);
    int x = orc.left + ((orc.right - orc.left) - ctx.W) / 2, y = orc.top + S(60);
    EnableWindow(owner, FALSE);
    HWND h = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"DnsPresetEdit", title, WS_POPUP, x, y, ctx.W, ctx.H, owner, NULL, g_hInst, &ctx);
    ShowWindow(h, SW_SHOW); UpdateWindow(h); SetForegroundWindow(h); SetFocus(h);
    MSG msg;
    while (!ctx.done && GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    EnableWindow(owner, TRUE); SetActiveWindow(owner);
    if (ctx.ok) p = ctx.p;
    return ctx.ok;
}

// ------------------------------------------------------------------ settings window (custom drawn, same style as widget)
enum { IT_SECTION, IT_SLIDER, IT_STEP, IT_COLOR, IT_FONT, IT_TOGGLE, IT_PRESET, IT_BTN, IT_NOTE };
enum { ID_OPAC = 1, ID_DARK, ID_BG, ID_FG, ID_ACC, ID_FONT, ID_W, ID_H, ID_TOP, ID_DESK, ID_AUTO, ID_ADD, ID_EDIT, ID_DEL, ID_UP, ID_DOWN };

struct SItem { int type = 0, id = 0, a = 0; RECT r = {}; std::wstring label, value; bool on = false, enabled = true; COLORREF col = 0; };

static std::vector<SItem> g_si;
static int g_sContentH = 0, g_sScroll = 0, g_sHover = -1, g_sHoverPart = 0, g_selP = 0;
static int g_repId = 0, g_repDir = 0;
static bool g_sDrag = false, g_sTracking = false, g_sDirty = false, g_autoOn = false;
static std::wstring g_sMsg;
static const int SETTINGS_W = 400;

static std::wstring FontLabel() {
    wchar_t b[160]; swprintf(b, 160, L"%ls, %dpt%ls%ls", g_cfg.font, g_cfg.fontPt, g_cfg.bold ? L", Bold" : L"", g_cfg.italic ? L", Italic" : L"");
    return b;
}

static void SLayout(int W) {
    g_si.clear();
    int y = S(2), pad = S(16);
    auto add = [&](int type, int id, int h) -> SItem& {
        SItem it; it.type = type; it.id = id; it.r = { 0, y, W, y + h }; g_si.push_back(it); y += h; return g_si.back(); };
    auto section = [&](const wchar_t* s) { y += S(8); add(IT_SECTION, 0, g_smallH + S(10)).label = s; };
    const int rowH = g_lineH + S(16);
    Theme t = TH();

    section(L"APPEARANCE");
    { auto& i = add(IT_SLIDER, ID_OPAC, g_lineH + S(38)); i.label = L"Opacity"; i.value = std::to_wstring(g_cfg.opacity) + L"%"; i.a = g_cfg.opacity; }
    { auto& i = add(IT_TOGGLE, ID_DARK, rowH); i.label = L"Dark mode"; i.on = g_cfg.dark; }
    { auto& i = add(IT_COLOR, ID_BG, rowH); i.label = g_cfg.dark ? L"Background (dark)" : L"Background (light)"; i.col = t.bg; }
    { auto& i = add(IT_COLOR, ID_FG, rowH); i.label = g_cfg.dark ? L"Text (dark)" : L"Text (light)"; i.col = t.fg; }
    { auto& i = add(IT_COLOR, ID_ACC, rowH); i.label = L"Accent"; i.col = t.ac; }
    { auto& i = add(IT_FONT, ID_FONT, rowH); i.label = L"Font"; i.value = FontLabel(); }

    section(L"WIDGET");
    { auto& i = add(IT_STEP, ID_W, rowH); i.label = L"Width"; i.value = std::to_wstring(g_cfg.w) + L" px"; }
    { auto& i = add(IT_STEP, ID_H, rowH); i.label = L"Height"; i.value = std::to_wstring(g_cfg.h) + L" px"; }
    { auto& i = add(IT_TOGGLE, ID_TOP, rowH); i.label = L"Always on top"; i.on = g_cfg.topmost && !g_cfg.desktopOnly; i.enabled = !g_cfg.desktopOnly; }
    { auto& i = add(IT_TOGGLE, ID_DESK, rowH); i.label = L"Desktop only (behind all windows)"; i.on = g_cfg.desktopOnly; }
    { auto& i = add(IT_TOGGLE, ID_AUTO, rowH); i.label = L"Start with Windows"; i.on = g_autoOn; }

    section(L"DNS PRESETS");
    g_selP = g_cfg.presets.empty() ? -1 : std::max(0, std::min(g_selP, (int)g_cfg.presets.size() - 1));
    for (int k = 0; k < (int)g_cfg.presets.size(); k++) {
        auto& i = add(IT_PRESET, 0, RowH()); i.a = k;
        i.label = g_cfg.presets[k].name; i.value = g_cfg.presets[k].d1 + (g_cfg.presets[k].d2.empty() ? L"" : L"  \u00B7  " + g_cfg.presets[k].d2);
        i.on = k == g_selP;
    }
    if (g_cfg.presets.empty()) add(IT_NOTE, 0, g_smallH + S(14)).label = L"No presets yet. Click Add to create one.";
    {
        int bh = g_lineH + S(14), gap = S(6), bw = (W - 2 * pad - 4 * gap) / 5, by = y + S(6);
        const int ids[5] = { ID_ADD, ID_EDIT, ID_DEL, ID_UP, ID_DOWN };
        const wchar_t* lb[5] = { L"Add", L"Edit", L"Delete", L"\u25B2", L"\u25BC" };
        int cnt = (int)g_cfg.presets.size();
        for (int k = 0; k < 5; k++) {
            SItem it; it.type = IT_BTN; it.id = ids[k]; it.label = lb[k];
            it.r = { pad + k * (bw + gap), by, pad + k * (bw + gap) + bw, by + bh };
            it.enabled = k == 0 || (g_selP >= 0 && (k < 3 || (k == 3 && g_selP > 0) || (k == 4 && g_selP < cnt - 1)));
            g_si.push_back(it);
        }
        y = by + bh + S(8);
    }
    add(IT_NOTE, 0, g_smallH + S(14)).label = L"Click a preset in the widget to apply it.";
    g_sContentH = y + S(8);
}

static void SEnsure() { RECT c; GetClientRect(g_hSettings, &c); SLayout(c.right); }
static int SMaxScroll() { RECT c; GetClientRect(g_hSettings, &c); return std::max(0, (int)(g_sContentH - (c.bottom - HeaderH()))); }
static void SClamp() { g_sScroll = std::max(0, std::min(g_sScroll, SMaxScroll())); }

static void SettingsRelayout() {
    if (!g_hSettings) return;
    HMONITOR mon = MonitorFromWindow(g_hSettings, MONITOR_DEFAULTTONEAREST); MONITORINFO mi = { sizeof mi }; GetMonitorInfoW(mon, &mi);
    int W = S(SETTINGS_W); SLayout(W);
    int want = HeaderH() + g_sContentH, maxH = (int)(mi.rcWork.bottom - mi.rcWork.top) - S(30), H = std::min(want, maxH);
    RECT wr; GetWindowRect(g_hSettings, &wr);
    int top = wr.top; if (top + H > mi.rcWork.bottom) top = std::max((int)mi.rcWork.top, (int)mi.rcWork.bottom - H);
    if (H != wr.bottom - wr.top || W != wr.right - wr.left || top != wr.top)
        SetWindowPos(g_hSettings, NULL, wr.left, top, W, H, SWP_NOZORDER | SWP_NOACTIVATE);
    SEnsure(); SClamp(); InvalidateRect(g_hSettings, NULL, FALSE);
}

// sub-rectangles of the controls inside a row
static RECT SwitchRect(const RECT& r) { int pad = S(16), w = S(42), h = S(22); return { r.right - pad - w, (r.top + r.bottom - h) / 2, r.right - pad, (r.top + r.bottom + h) / 2 }; }
static RECT SwatchRect(const RECT& r) { int pad = S(16), w = S(56), h = S(24); return { r.right - pad - w, (r.top + r.bottom - h) / 2, r.right - pad, (r.top + r.bottom + h) / 2 }; }
static RECT FontBtnRect(const RECT& r) { int pad = S(16), h = g_lineH + S(8); return { r.left + pad + S(90), (r.top + r.bottom - h) / 2, r.right - pad, (r.top + r.bottom + h) / 2 }; }
static void StepRects(const RECT& r, RECT& mi, RECT& va, RECT& pl) {
    int pad = S(16), b = S(28), vw = S(84), cy = (r.top + r.bottom) / 2;
    pl = { r.right - pad - b, cy - b / 2, r.right - pad, cy + b / 2 };
    va = { pl.left - vw, cy - b / 2, pl.left, cy + b / 2 };
    mi = { va.left - b, cy - b / 2, va.left, cy + b / 2 };
}
static RECT SliderTrack(const RECT& r) { int pad = S(16); return { r.left + pad + S(8), r.bottom - S(16), r.right - pad - S(8), r.bottom - S(12) }; }

static int SHit(int x, int y, int* part) {
    *part = 0; int hh = HeaderH(); if (y < hh) return -1;
    int cy = y - hh + g_sScroll; POINT p = { x, cy };
    for (int i = 0; i < (int)g_si.size(); i++) {
        const SItem& it = g_si[i];
        if (it.type == IT_SECTION || it.type == IT_NOTE) continue;
        if (!PtInRect(&it.r, p)) continue;
        if (it.type == IT_STEP) {
            RECT a, b, c; StepRects(it.r, a, b, c);
            if (PtInRect(&a, p)) *part = 1; else if (PtInRect(&c, p)) *part = 2;
        }
        return i;
    }
    return -1;
}

static void SettingsMsg(const std::wstring& m) { g_sMsg = m; SetTimer(g_hSettings, TMR_SMSG, 5000, NULL); InvalidateRect(g_hSettings, NULL, FALSE); }

static void SPaint(HWND h) {
    BufPaint bp(h, 255); if (!bp.dc) return; HDC dc = bp.dc; int W = bp.W, H = bp.H;
    Theme t = TH(); SLayout(W); SClamp();
    RECT rc = { 0, 0, W, H }; FillRc(dc, rc, t.bg);
    int hh = HeaderH();

    int save = SaveDC(dc); IntersectClipRect(dc, 0, hh, W, H);
    int off = hh - g_sScroll;
    for (int idx = 0; idx < (int)g_si.size(); idx++) {
        SItem it = g_si[idx]; OffsetRect(&it.r, 0, off);
        if (it.r.bottom < hh || it.r.top > H) continue;
        bool hov = idx == g_sHover; int pad = S(16);
        RECT lr = { it.r.left + pad, it.r.top, it.r.right - pad, it.r.bottom };
        switch (it.type) {
        case IT_SECTION: {
            RECT sr = { pad, it.r.top + S(4), W - pad, it.r.bottom };
            DrawTxt(dc, g_fSmall, t.ac, it.label, sr, DT_LEFT | DT_BOTTOM);
            RECT ln = { pad, it.r.bottom - 1, W - pad, it.r.bottom }; FillRc(dc, ln, t.line);
            break; }
        case IT_NOTE:
            DrawTxt(dc, g_fSmall, t.dim, it.label, lr, DT_LEFT | DT_VCENTER); break;
        case IT_SLIDER: {
            RECT top = { lr.left, it.r.top + S(8), lr.right, it.r.top + S(8) + g_lineH };
            DrawTxt(dc, g_fMain, t.fg, it.label, top, DT_LEFT | DT_TOP);
            DrawTxt(dc, g_fMain, t.dim, it.value, top, DT_RIGHT | DT_TOP);
            RECT tr = SliderTrack(it.r);
            RoundBox(dc, tr, Mix(t.bg, t.fg, 20), S(4));
            int kx = tr.left + (tr.right - tr.left) * (it.a - 20) / 80;
            RECT fl = { tr.left, tr.top, kx, tr.bottom }; RoundBox(dc, fl, t.ac, S(4));
            Dot(dc, (float)kx, (tr.top + tr.bottom) / 2.0f, (float)S(8), RGB(255, 255, 255), true, t.ac, (float)S(2));
            break; }
        case IT_TOGGLE:
            if (hov && it.enabled) RoundBox(dc, { S(6), it.r.top + S(1), W - S(6), it.r.bottom - S(1) }, Mix(t.bg, t.fg, 7), S(8));
            DrawTxt(dc, g_fMain, it.enabled ? t.fg : Mix(t.fg, t.bg, 60), it.label, lr, DT_LEFT | DT_VCENTER);
            DrawSwitch(dc, SwitchRect(it.r), it.on, it.enabled, t); break;
        case IT_COLOR: {
            if (hov) RoundBox(dc, { S(6), it.r.top + S(1), W - S(6), it.r.bottom - S(1) }, Mix(t.bg, t.fg, 7), S(8));
            DrawTxt(dc, g_fMain, t.fg, it.label, lr, DT_LEFT | DT_VCENTER);
            RoundBox(dc, SwatchRect(it.r), it.col, S(8), true, Mix(t.bg, t.fg, 45));
            break; }
        case IT_FONT: {
            DrawTxt(dc, g_fMain, t.fg, it.label, lr, DT_LEFT | DT_VCENTER);
            RECT fb = FontBtnRect(it.r);
            RoundBox(dc, fb, Mix(t.bg, t.fg, hov ? 18 : 10), S(8));
            RECT tx = fb; tx.left += S(10); tx.right -= S(10);
            DrawTxt(dc, g_fSmall, t.fg, it.value, tx, DT_LEFT | DT_VCENTER);
            break; }
        case IT_STEP: {
            DrawTxt(dc, g_fMain, t.fg, it.label, lr, DT_LEFT | DT_VCENTER);
            RECT a, b, c; StepRects(it.r, a, b, c);
            RoundBox(dc, a, Mix(t.bg, t.fg, hov && g_sHoverPart == 1 ? 22 : 11), S(8));
            RoundBox(dc, c, Mix(t.bg, t.fg, hov && g_sHoverPart == 2 ? 22 : 11), S(8));
            DrawTxt(dc, g_fMain, t.fg, L"\u2212", a, DT_CENTER | DT_VCENTER);
            DrawTxt(dc, g_fMain, t.fg, L"+", c, DT_CENTER | DT_VCENTER);
            DrawTxt(dc, g_fMain, t.fg, it.value, b, DT_CENTER | DT_VCENTER);
            break; }
        case IT_PRESET: {
            RECT row = { S(6), it.r.top + S(2), W - S(6), it.r.bottom - S(2) };
            if (it.on) { RoundBox(dc, row, Mix(t.bg, t.ac, 22), S(10)); RECT bar = { row.left + S(3), row.top + S(8), row.left + S(6), row.bottom - S(8) }; RoundBox(dc, bar, t.ac, S(3)); }
            else if (hov) RoundBox(dc, row, Mix(t.bg, t.fg, 9), S(10));
            RECT nr = { row.left + S(14), row.top + S(6), row.right - S(14), row.top + S(6) + g_lineH };
            RECT ar = { nr.left, nr.bottom, nr.right, nr.bottom + g_smallH };
            DrawTxt(dc, g_fMain, t.fg, it.label, nr, DT_LEFT | DT_TOP);
            DrawTxt(dc, g_fSmall, t.dim, it.value, ar, DT_LEFT | DT_TOP);
            break; }
        case IT_BTN:
            DrawPill(dc, it.r, it.label, (it.id == ID_UP || it.id == ID_DOWN) ? g_fSym : g_fMain, hov, it.id == ID_ADD, it.enabled, t); break;
        }
    }
    int ms = SMaxScroll();
    if (ms > 0) {
        int viewH = H - hh, th = std::max((int)S(20), viewH * viewH / g_sContentH);
        int ty = hh + (int)((long long)(viewH - th) * g_sScroll / ms);
        RECT r = { W - S(5), ty, W - S(2), ty + th }; RoundBox(dc, r, Mix(t.bg, t.fg, 30), S(3));
    }
    RestoreDC(dc, save);

    RECT cb = BtnRectAt(W, hh, 1);
    DrawHeaderBar(dc, W, hh, t, L"Settings", g_sMsg.empty() ? std::wstring(L"Changes apply instantly") : g_sMsg, g_sMsg.empty() ? t.dim : t.ac, cb.left);
    DrawIconBtn(dc, cb, L"\u2715", g_sHover == -2, true, t);
    DrawBorder(dc, W, H, t);
}

static bool PickColor(HWND o, COLORREF& c) {
    static COLORREF cust[16];
    CHOOSECOLORW cc = { sizeof cc }; cc.hwndOwner = o; cc.rgbResult = c; cc.lpCustColors = cust; cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (ChooseColorW(&cc)) { c = cc.rgbResult; return true; }
    return false;
}

static void PresetsChanged() { g_cfg.presets.empty() ? (void)(g_selP = -1) : (void)0; ClampScroll(); SettingsRelayout(); InvalidateRect(g_hMain, NULL, FALSE); SaveConfig(); }

static void DoEditSelected() {
    if (g_selP < 0 || g_selP >= (int)g_cfg.presets.size()) return;
    Preset p = g_cfg.presets[g_selP];
    if (EditPreset(g_hSettings, p, L"Edit DNS preset")) { g_cfg.presets[g_selP] = p; PresetsChanged(); }
}

static void SStep() {
    if (g_repId == ID_W) g_cfg.w = std::max(180, std::min(g_cfg.w + g_repDir * 10, 900));
    else if (g_repId == ID_H) g_cfg.h = std::max(120, std::min(g_cfg.h + g_repDir * 10, 1400));
    g_sDirty = true; ApplyLive(false);
}

static void SSetSlider(int x) {
    for (auto& it : g_si) if (it.type == IT_SLIDER) {
        RECT tr = SliderTrack(it.r);
        int v = 20 + (x - tr.left) * 80 / std::max(1, (int)(tr.right - tr.left));
        v = std::max(20, std::min(v, 100));
        if (v != g_cfg.opacity) { g_cfg.opacity = v; g_sDirty = true; ApplyLive(false); }
        return;
    }
}

static void SClick(HWND h, int x, int y, bool dbl) {
    int hh = HeaderH();
    RECT W0; GetClientRect(h, &W0);
    RECT cb = BtnRectAt(W0.right, hh, 1); POINT pt = { x, y };
    if (PtInRect(&cb, pt)) { DestroyWindow(h); return; }
    if (y < hh) { ReleaseCapture(); SendMessageW(h, WM_NCLBUTTONDOWN, HTCAPTION, 0); return; }
    SEnsure(); int part; int i = SHit(x, y, &part); if (i < 0) return;
    int type = g_si[i].type, id = g_si[i].id, a = g_si[i].a; bool enabled = g_si[i].enabled;
    switch (type) {
    case IT_SLIDER: g_sDrag = true; SetCapture(h); SSetSlider(x); break;
    case IT_STEP:
        if (part) { g_repId = id; g_repDir = part == 1 ? -1 : 1; SStep(); SetCapture(h); SetTimer(h, TMR_REP, 400, NULL); }
        break;
    case IT_COLOR: {
        COLORREF& c = id == ID_ACC ? g_cfg.accent : id == ID_BG ? (g_cfg.dark ? g_cfg.bgD : g_cfg.bgL) : (g_cfg.dark ? g_cfg.fgD : g_cfg.fgL);
        if (PickColor(h, c)) ApplyLive();
        break; }
    case IT_FONT: {
        LOGFONTW lf = {}; wcsncpy(lf.lfFaceName, g_cfg.font, LF_FACESIZE - 1);
        lf.lfHeight = -MulDiv(g_cfg.fontPt, 96, 72); lf.lfWeight = g_cfg.bold ? FW_BOLD : FW_NORMAL; lf.lfItalic = g_cfg.italic; lf.lfCharSet = DEFAULT_CHARSET;
        CHOOSEFONTW cf = { sizeof cf }; cf.hwndOwner = h; cf.lpLogFont = &lf; cf.Flags = CF_SCREENFONTS | CF_INITTOLOGFONTSTRUCT | CF_NOSCRIPTSEL | CF_LIMITSIZE;
        cf.nSizeMin = 6; cf.nSizeMax = 40;
        if (ChooseFontW(&cf)) {
            wcsncpy(g_cfg.font, lf.lfFaceName, LF_FACESIZE - 1); g_cfg.fontPt = std::max(6, std::min(cf.iPointSize / 10, 40));
            g_cfg.bold = lf.lfWeight >= 600; g_cfg.italic = lf.lfItalic != 0; ApplyLive();
        }
        break; }
    case IT_TOGGLE:
        if (!enabled) break;
        if (id == ID_DARK) { g_cfg.dark = !g_cfg.dark; ApplyLive(); }
        else if (id == ID_TOP) { g_cfg.topmost = !g_cfg.topmost; ApplyLive(); }
        else if (id == ID_DESK) { g_cfg.desktopOnly = !g_cfg.desktopOnly; ApplyLive(); }
        else if (id == ID_AUTO) {
            bool want = !g_autoOn;
            if (SetAutostart(want)) g_autoOn = want;
            else { g_autoOn = AutostartEnabled(); SettingsMsg(L"Could not change startup task (run as admin)"); }
            SettingsRelayout();
        }
        break;
    case IT_PRESET: g_selP = a; SettingsRelayout(); if (dbl) DoEditSelected(); break;
    case IT_BTN: {
        if (!enabled) break;
        int cnt = (int)g_cfg.presets.size();
        if (id == ID_ADD) { Preset p; if (EditPreset(h, p, L"Add DNS preset")) { g_cfg.presets.push_back(p); g_selP = cnt; PresetsChanged(); } }
        else if (id == ID_EDIT) DoEditSelected();
        else if (id == ID_DEL) { g_cfg.presets.erase(g_cfg.presets.begin() + g_selP); g_selP = std::min(g_selP, cnt - 2); PresetsChanged(); }
        else if (id == ID_UP) { std::swap(g_cfg.presets[g_selP], g_cfg.presets[g_selP - 1]); g_selP--; PresetsChanged(); }
        else if (id == ID_DOWN) { std::swap(g_cfg.presets[g_selP], g_cfg.presets[g_selP + 1]); g_selP++; PresetsChanged(); }
        break; }
    }
}

static LRESULT CALLBACK SettingsProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_PAINT: SPaint(h); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: SEnsure(); SClamp(); InvalidateRect(h, NULL, FALSE); return 0;
    case WM_LBUTTONDOWN: SClick(h, GET_X_LPARAM(l), GET_Y_LPARAM(l), false); return 0;
    case WM_LBUTTONDBLCLK: SClick(h, GET_X_LPARAM(l), GET_Y_LPARAM(l), true); return 0;
    case WM_LBUTTONUP:
        if (GetCapture() == h) ReleaseCapture();
        KillTimer(h, TMR_REP); g_sDrag = false; g_repId = 0;
        if (g_sDirty) { g_sDirty = false; SaveConfig(); }
        return 0;
    case WM_TIMER:
        if (w == TMR_REP && g_repId) { SetTimer(h, TMR_REP, 70, NULL); SStep(); }
        else if (w == TMR_SMSG) { KillTimer(h, TMR_SMSG); g_sMsg.clear(); InvalidateRect(h, NULL, FALSE); }
        return 0;
    case WM_MOUSEMOVE: {
        int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
        if (g_sDrag) { SSetSlider(x); return 0; }
        RECT c; GetClientRect(h, &c); RECT cb = BtnRectAt(c.right, HeaderH(), 1); POINT p = { x, y };
        int part = 0, hv = PtInRect(&cb, p) ? -2 : SHit(x, y, &part);
        if (hv != g_sHover || part != g_sHoverPart) { g_sHover = hv; g_sHoverPart = part; InvalidateRect(h, NULL, FALSE); }
        if (!g_sTracking) { TRACKMOUSEEVENT te = { sizeof te, TME_LEAVE, h, 0 }; TrackMouseEvent(&te); g_sTracking = true; }
        return 0; }
    case WM_MOUSELEAVE: g_sTracking = false; g_sHover = -1; g_sHoverPart = 0; InvalidateRect(h, NULL, FALSE); return 0;
    case WM_SETCURSOR:
        if (LOWORD(l) == HTCLIENT && g_sHover != -1) {
            bool ok = g_sHover == -2 || (g_sHover >= 0 && g_sHover < (int)g_si.size() && g_si[g_sHover].enabled && (g_si[g_sHover].type != IT_STEP || g_sHoverPart));
            if (ok) { SetCursor(LoadCursorW(NULL, IDC_HAND)); return TRUE; }
        }
        break;
    case WM_MOUSEWHEEL:
        g_sScroll -= GET_WHEEL_DELTA_WPARAM(w) * RowH() / 2 / WHEEL_DELTA; SClamp(); InvalidateRect(h, NULL, FALSE); return 0;
    case WM_KEYDOWN: if (w == VK_ESCAPE) DestroyWindow(h); return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: g_hSettings = NULL; g_sHover = -1; return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static void OpenSettings() {
    if (g_hSettings) { SetForegroundWindow(g_hSettings); return; }
    g_autoOn = AutostartEnabled(); g_sScroll = 0; g_sHover = -1; g_sMsg.clear();
    RECT mr; GetWindowRect(g_hMain, &mr);
    HMONITOR mon = MonitorFromWindow(g_hMain, MONITOR_DEFAULTTONEAREST); MONITORINFO mi = { sizeof mi }; GetMonitorInfoW(mon, &mi);
    int ww = S(SETTINGS_W); SLayout(ww);
    int wh = std::min(HeaderH() + g_sContentH, (int)(mi.rcWork.bottom - mi.rcWork.top) - S(30));
    int x = mr.left - ww - S(10); if (x < mi.rcWork.left) x = mr.right + S(10);
    if (x + ww > mi.rcWork.right) x = mi.rcWork.right - ww;
    int y = std::max((int)mi.rcWork.top, std::min((int)mr.top, (int)mi.rcWork.bottom - wh));
    g_hSettings = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"DnsWidgetSettings", L"DNS Widget Settings", WS_POPUP, x, y, ww, wh, g_hMain, NULL, g_hInst, NULL);
    ShowWindow(g_hSettings, SW_SHOW); UpdateWindow(g_hSettings); SetForegroundWindow(g_hSettings);
}

// ------------------------------------------------------------------ main window
static void ShowContextMenu(HWND h, int x, int y) {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, 1, L"Settings...");
    AppendMenuW(m, MF_STRING, 2, L"Refresh");
    AppendMenuW(m, MF_STRING | (g_cfg.dark ? MF_CHECKED : 0), 6, L"Dark mode");
    AppendMenuW(m, MF_STRING | (g_cfg.topmost ? MF_CHECKED : 0) | (g_cfg.desktopOnly ? MF_GRAYED : 0), 3, L"Always on top");
    AppendMenuW(m, MF_STRING | (g_cfg.desktopOnly ? MF_CHECKED : 0), 5, L"Desktop only");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, 4, L"Exit");
    POINT p = { x, y }; ClientToScreen(h, &p);
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, h, NULL);
    DestroyMenu(m);
    if (cmd == 1) OpenSettings();
    else if (cmd == 2) { RefreshCurrent(); InvalidateRect(h, NULL, FALSE); }
    else if (cmd == 3) { g_cfg.topmost = !g_cfg.topmost; ApplyLive(); }
    else if (cmd == 5) { g_cfg.desktopOnly = !g_cfg.desktopOnly; ApplyLive(); }
    else if (cmd == 6) { g_cfg.dark = !g_cfg.dark; ApplyLive(); }
    else if (cmd == 4) DestroyWindow(h);
}

static LRESULT CALLBACK MainProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_PAINT: DoPaint(h); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_WINDOWPOSCHANGING:
        if (g_cfg.desktopOnly) {
            WINDOWPOS* wp = (WINDOWPOS*)l; HWND a = DesktopAnchor();
            if (a && a != h) { wp->hwndInsertAfter = a; wp->flags &= ~SWP_NOZORDER; }
        }
        break;
    case WM_MOUSEACTIVATE:
        if (g_cfg.desktopOnly) return MA_NOACTIVATE;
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
    { Gdiplus::GdiplusStartupInput gi; Gdiplus::GdiplusStartup(&g_gdipToken, &gi, NULL); }
    HDC sdc = GetDC(NULL); g_dpi = GetDeviceCaps(sdc, LOGPIXELSY); ReleaseDC(NULL, sdc);
    WSADATA wsa; WSAStartup(MAKEWORD(2, 2), &wsa);

    InitIniPath(); LoadConfig();
    RebuildFonts();

    WNDCLASSEXW wc = { sizeof wc }; wc.hInstance = hInst; wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpfnWndProc = MainProc; wc.lpszClassName = L"DnsWidgetMain"; RegisterClassExW(&wc);
    wc.style = CS_DBLCLKS; wc.lpfnWndProc = SettingsProc; wc.lpszClassName = L"DnsWidgetSettings"; RegisterClassExW(&wc);
    wc.style = CS_DBLCLKS; wc.lpfnWndProc = EditProc; wc.lpszClassName = L"DnsPresetEdit"; RegisterClassExW(&wc);

    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int W = S(g_cfg.w), H = S(g_cfg.h), x = wa.right - W - S(24), y = wa.top + S(24);
    if (g_cfg.hasPos) {
        int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN), vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        if (g_cfg.x > vx - W + S(60) && g_cfg.x < vx + vw - S(60) && g_cfg.y >= vy && g_cfg.y < vy + vh - S(40)) { x = g_cfg.x; y = g_cfg.y; }
    }
    g_hMain = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | ((g_cfg.topmost && !g_cfg.desktopOnly) ? WS_EX_TOPMOST : 0), L"DnsWidgetMain", L"DNS Switcher",
                              WS_POPUP, x, y, W, H, NULL, NULL, hInst, NULL);
    UpdateRegion(); RefreshCurrent();
    SetTimer(g_hMain, TMR_REFRESH, 10000, NULL);
    SetTimer(g_hMain, TMR_ZORDER, 1000, NULL);
    ShowWindow(g_hMain, SW_SHOWNOACTIVATE); EnforceDesktopZ(); UpdateWindow(g_hMain);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    SaveConfig();
    Gdiplus::GdiplusShutdown(g_gdipToken);
    WSACleanup(); CloseHandle(mtx);
    return 0;
}
