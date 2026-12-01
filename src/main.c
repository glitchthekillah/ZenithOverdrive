// ZenithOverdrive - tiny tray app. Gaming Mode kills everything non-essential
// in your session and keeps it dead unless YOU launch it. Normal Mode = hands off.
// Pure Win32 + C, no runtime, ~1 MB RAM. Runs as admin but refuses to touch
// anything in C:\Windows, OS-critical processes, other sessions, or core services.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <winsvc.h>
#include <wchar.h>
#include <dwmapi.h>

#define WM_TRAY     (WM_APP + 1)
#define ID_GAMING   1
#define ID_NORMAL   2
#define ID_EDIT     3
#define ID_STARTUP  4
#define ID_EXIT     5
#define ID_HOTKEY   6
#define ID_EDITSVC  7
#define ID_CLOSEALL 8
#define TIMER_SCAN  1
#define SCAN_MS     1000
#define MAXP        4096
#define MAXW        128

enum { S_NONE, S_IGNORE, S_TRUST, S_DEAD, S_TRUSTDIR };
// S_TRUST    = anything it launches is allowed too (you launched it, or a game launcher)
// S_TRUSTDIR = only its own helpers (exes from the same install folder) are allowed

typedef struct { DWORD pid, ppid; BYTE st, root; } Proc;

static Proc known[MAXP]; static int nknown;
static WCHAR wl[MAXW][64]; static BYTE wlTrim[MAXW], wlLaunch[MAXW]; static int nwl;
#define MAXR 64
static WCHAR roots[MAXR][MAX_PATH]; static int nroots;
static WCHAR cfg[MAX_PATH], svcCfg[MAX_PATH], exe[MAX_PATH], winDir[MAX_PATH];
static int winDirLen;
static NOTIFYICONDATAW nid;
static HWND hwnd;
static BOOL gaming, ignoreWL, noConfirm;
static DWORD mySession, myPid, killed;
static HICON icoGame, icoNormal;
static HANDLE dryLog;                                       // --dry-run: log instead of acting
static void logw(const WCHAR *fmt, ...) {
    if (!dryLog) return;
    WCHAR b[1024]; char u[2048]; va_list a; va_start(a, fmt); wvsprintfW(b, fmt, a); va_end(a);
    DWORD w, n = WideCharToMultiByte(CP_UTF8, 0, b, -1, u, sizeof u, 0, 0);
    if (n) WriteFile(dryLog, u, n - 1, &w, 0);
}

// Windows shell bits that must never be killed (not trusted as parents either).
static const WCHAR *SAFE[] = {
    L"explorer.exe", L"sihost.exe", L"svchost.exe", L"taskhostw.exe", L"ctfmon.exe",
    L"dwm.exe", L"csrss.exe", L"winlogon.exe", L"fontdrvhost.exe", L"conhost.exe",
    L"RuntimeBroker.exe", L"dllhost.exe", L"StartMenuExperienceHost.exe",
    L"ShellExperienceHost.exe", L"ShellHost.exe", L"SearchHost.exe", L"SearchApp.exe",
    L"TextInputHost.exe", L"ApplicationFrameHost.exe", L"SystemSettings.exe",
    L"SystemSettingsBroker.exe", L"SecurityHealthSystray.exe", L"smartscreen.exe",
    L"LockApp.exe", L"LogonUI.exe", L"userinit.exe", L"audiodg.exe", L"Taskmgr.exe",
    L"WUDFHost.exe", L"dasHost.exe", L"UserOOBEBroker.exe", L"consent.exe",
    L"WindowsTerminal.exe", L"OpenConsole.exe", L"notepad.exe", L"SnippingTool.exe",
    L"ScreenClippingHost.exe", 0 };
// Processes launched by these count as "you opened it".
static const WCHAR *LAUNCHERS[] = { L"explorer.exe", L"Taskmgr.exe", 0 };

static BOOL inList(const WCHAR **l, const WCHAR *n) {
    for (; *l; l++) if (!lstrcmpiW(*l, n)) return TRUE; return FALSE;
}
static int findWL(const WCHAR *n) {
    for (int i = 0; i < nwl; i++) if (!lstrcmpiW(wl[i], n)) return i; return -1;
}
// Whitelisted game launchers: their children (your games) are always allowed.
static const WCHAR *GAME_LAUNCHERS[] = {
    L"steam.exe", L"EpicGamesLauncher.exe", L"RiotClientServices.exe", L"Battle.net.exe",
    L"EADesktop.exe", L"GalaxyClient.exe", L"upc.exe", L"UbisoftConnect.exe", 0 };

static BOOL imageDir(DWORD pid, WCHAR *out) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return FALSE;
    DWORD n = MAX_PATH; BOOL ok = QueryFullProcessImageNameW(h, 0, out, &n);
    CloseHandle(h);
    if (!ok) return FALSE;
    for (WCHAR *p = out + lstrlenW(out); p > out; p--) if (p[-1] == L'\\') { *p = 0; break; }
    return TRUE;
}
static int addRoot(DWORD pid) {
    WCHAR d[MAX_PATH];
    if (!imageDir(pid, d)) return -1;
    for (int i = 0; i < nroots; i++) if (!lstrcmpiW(roots[i], d)) return i;
    if (nroots == MAXR) return -1;
    lstrcpyW(roots[nroots], d); return nroots++;
}
static BOOL underRoot(DWORD pid, int r) {
    WCHAR d[MAX_PATH]; int n = lstrlenW(roots[r]);
    return imageDir(pid, d) && CompareStringOrdinal(d, min(lstrlenW(d), n), roots[r], n, TRUE) == CSTR_EQUAL && lstrlenW(d) >= n;
}

static void loadConfig(void) {
    HANDLE f = CreateFileW(cfg, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
    if (f == INVALID_HANDLE_VALUE) {
        static const char def[] =
            "; ZenithOverdrive whitelist: one .exe per line. These (and anything they\r\n"
            "; launch) survive Gaming Mode. Add your game exe, mouse/keyboard software etc.\r\n"
            "; Lines starting with ; are comments. Save, then switch modes to reload.\r\n"
            "; Whitelisted apps keep their own helpers; anything else they open (e.g. a\r\n"
            "; browser from a Discord link) is closed. Prefix with + to allow everything\r\n"
            "; it launches (Steam/Epic/Riot etc. already work that way). Prefix with ~ to\r\n"
            "; also trim its RAM every 30s in Gaming Mode.\r\n"
            "~Discord.exe\r\n~Spotify.exe\r\nSpotifyLauncher.exe\r\nsteam.exe\r\n~steamwebhelper.exe\r\n"
            "ZenithOverdrive.exe\r\nZenithClipper.exe\r\nZenithClipper.Recorder.exe\r\n"
            "; RobloxPlayerBeta.exe\r\n";
        f = CreateFileW(cfg, GENERIC_WRITE, 0, 0, CREATE_NEW, 0, 0);
        DWORD w; if (f != INVALID_HANDLE_VALUE) { WriteFile(f, def, sizeof def - 1, &w, 0); CloseHandle(f); }
        f = CreateFileW(cfg, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
        if (f == INVALID_HANDLE_VALUE) return;
    }
    static char buf[8192]; DWORD r = 0;
    ReadFile(f, buf, sizeof buf - 1, &r, 0); CloseHandle(f); buf[r] = 0;
    nwl = 0;
    for (char *p = buf; *p && nwl < MAXW;) {
        char *e = p; while (*e && *e != '\r' && *e != '\n') e++;
        char c = *e; *e = 0;
        while (*p == ' ' || *p == '\t') p++;
        char *t = e; while (t > p && (t[-1] == ' ' || t[-1] == '\t')) *--t = 0;
        if (*p && *p != ';') {
            wlTrim[nwl] = wlLaunch[nwl] = 0;                 // ~name = trim RAM, +name = trust everything it launches
            for (;; p++) { if (*p == '~') wlTrim[nwl] = 1; else if (*p == '+') wlLaunch[nwl] = 1; else break; }
            MultiByteToWideChar(CP_UTF8, 0, p, -1, wl[nwl++], 64);
        }
        p = c ? e + 1 : e;
    }
}

// Push idle memory of ~marked apps (Discord etc.) out of RAM. Skips whichever
// app you're currently looking at so it never feels laggy.
static void trimApps(void) {
    DWORD fgPid = 0; GetWindowThreadProcessId(GetForegroundWindow(), &fgPid);
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (s == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe = { sizeof pe };
    for (BOOL ok = Process32FirstW(s, &pe); ok; ok = Process32NextW(s, &pe)) {
        int i; for (i = 0; i < nwl; i++) if (wlTrim[i] && !lstrcmpiW(wl[i], pe.szExeFile)) break;
        if (i == nwl || pe.th32ProcessID == fgPid || pe.th32ParentProcessID == fgPid) continue;
        HANDLE h = OpenProcess(PROCESS_SET_QUOTA | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        if (h) { SetProcessWorkingSetSize(h, (SIZE_T)-1, (SIZE_T)-1); CloseHandle(h); }
    }
    CloseHandle(s);
}

static int findKnown(DWORD pid) {
    for (int i = 0; i < nknown; i++) if (known[i].pid == pid) return i; return -1;
}

typedef struct { DWORD pid, ppid; WCHAR name[64]; BYTE st, root; } Cur;
static Cur cur[MAXP]; static int ncur;

static int findCur(DWORD pid) {
    for (int i = 0; i < ncur; i++) if (cur[i].pid == pid) return i; return -1;
}

// Decide a new process's fate. initial = first scan after entering Gaming Mode
// (then even stuff you opened earlier gets closed).
static BYTE decide(int i, BOOL initial, int depth) {
    Cur *c = &cur[i];
    if (c->st) return c->st;
    DWORD sess = 0;
    if (c->pid == myPid || c->pid <= 4 || !ProcessIdToSessionId(c->pid, &sess) || sess != mySession)
        return c->st = S_IGNORE;
    if (!lstrcmpiW(c->name, L"ZenithOverdrive.exe"))
        return c->st = S_TRUST;
    int w = ignoreWL ? -1 : findWL(c->name);
    if (w >= 0) {
        if (wlLaunch[w] || inList(GAME_LAUNCHERS, c->name)) return c->st = S_TRUST;
        int r = addRoot(c->pid);
        if (r < 0) return c->st = S_TRUST;
        c->root = (BYTE)r; return c->st = S_TRUSTDIR;
    }
    BYTE ps = S_NONE, proot = 0; const WCHAR *pname = 0;
    int pk = findKnown(c->ppid);
    int pc = findCur(c->ppid);
    if (pc >= 0) pname = cur[pc].name;
    if (pk >= 0) { ps = known[pk].st; proot = known[pk].root; }
    else if (pc >= 0 && depth < 32) { ps = decide(pc, initial, depth + 1); proot = cur[pc].root; }
    if (ps == S_TRUST) return c->st = S_TRUST;              // launched by you / a game launcher
    if (ps == S_TRUSTDIR && underRoot(c->pid, proot)) {     // whitelisted app's own helper
        c->root = proot; return c->st = S_TRUSTDIR;
    }
    if (pname && !initial && inList(LAUNCHERS, pname))      // you launched it
        return c->st = S_TRUST;
    if (inList(SAFE, c->name)) return c->st = S_IGNORE;
    return c->st = S_DEAD;
}

// Last line of defence before any kill (we run as admin, so be paranoid):
// never touch anything living in C:\Windows or flagged critical by the OS.
static BOOL safeToKill(DWORD pid, HANDLE *out) {
    HANDLE h = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return FALSE;
    WCHAR path[MAX_PATH]; DWORD n = MAX_PATH; BOOL crit = FALSE;
    typedef BOOL (WINAPI *IPC)(HANDLE, PBOOL);
    static IPC isCrit; if (!isCrit) isCrit = (IPC)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "IsProcessCritical");
    if (!QueryFullProcessImageNameW(h, 0, path, &n) ||
        CompareStringOrdinal(path, winDirLen, winDir, winDirLen, TRUE) == CSTR_EQUAL ||
        (isCrit && isCrit(h, &crit) && crit)) { CloseHandle(h); return FALSE; }
    *out = h; return TRUE;
}

// ---- Services: only ones listed in services.txt, never the hard-protected
// ones below, never ones with running dependents. Restored on Normal/Exit.
static const WCHAR *SVC_NEVER[] = {
    L"RpcSs", L"RpcEptMapper", L"DcomLaunch", L"LSM", L"SamSs", L"EventLog", L"PlugPlay",
    L"Power", L"ProfSvc", L"Schedule", L"gpsvc", L"CryptSvc", L"Winmgmt", L"BFE", L"mpssvc",
    L"WinDefend", L"wscsvc", L"SecurityHealthService", L"Sense", L"Audiosrv", L"AudioEndpointBuilder",
    L"Dhcp", L"Dnscache", L"nsi", L"NlaSvc", L"netprofm", L"WlanSvc", L"LanmanWorkstation",
    L"BrokerInfrastructure", L"CoreMessagingRegistrar", L"StateRepository", L"UserManager",
    L"SystemEventsBroker", L"TimeBrokerSvc", L"Themes", L"FontCache", L"hidserv", L"TabletInputService",
    L"camsvc", L"AppXSvc", L"ClipSVC", L"TokenBroker", L"KeyIso", L"VaultSvc", L"Netlogon", L"msiserver",
    L"TrustedInstaller", L"EasyAntiCheat", L"EasyAntiCheat_EOS", L"BEService", L"vgc", L"vgk",
    L"FACEIT", L"NVDisplay.ContainerLocalSystem", L"AMD External Events Utility", L"Steam Client Service",
    L"WdiServiceHost", L"DispBrokerDesktopSvc", L"DeviceAssociationService", L"DsmSvc", 0 };
static WCHAR svcs[MAXW][64]; static int nsvcs;
static WCHAR stopped[MAXW][64]; static int nstopped;

static void loadServices(void) {
    HANDLE f = CreateFileW(svcCfg, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
    if (f == INVALID_HANDLE_VALUE) {
        static const char def[] =
            "; Services ZenithOverdrive stops in Gaming Mode and restarts in Normal Mode.\r\n"
            "; Use the service NAME (services.msc > Properties), not the display name.\r\n"
            "; Core Windows/network/audio/security/anti-cheat services are refused even if listed.\r\n"
            "SysMain\r\nWSearch\r\nDiagTrack\r\ndmwappushservice\r\nWerSvc\r\nPcaSvc\r\nTrkWks\r\n"
            "MapsBroker\r\nlfsvc\r\nRetailDemo\r\nFax\r\nSpooler\r\nWMPNetworkSvc\r\n"
            "wuauserv\r\nUsoSvc\r\nBITS\r\nDoSvc\r\n"
            "edgeupdate\r\nedgeupdatem\r\nMicrosoftEdgeElevationService\r\ngupdate\r\ngupdatem\r\n"
            "GoogleChromeElevationService\r\nAdobeARMservice\r\nClickToRunSvc\r\nOneDrive Updater Service\r\n";
        f = CreateFileW(svcCfg, GENERIC_WRITE, 0, 0, CREATE_NEW, 0, 0);
        DWORD w; if (f != INVALID_HANDLE_VALUE) { WriteFile(f, def, sizeof def - 1, &w, 0); CloseHandle(f); }
        f = CreateFileW(svcCfg, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
        if (f == INVALID_HANDLE_VALUE) return;
    }
    static char buf[8192]; DWORD r = 0;
    ReadFile(f, buf, sizeof buf - 1, &r, 0); CloseHandle(f); buf[r] = 0;
    nsvcs = 0;
    for (char *p = buf; *p && nsvcs < MAXW;) {
        char *e = p; while (*e && *e != '\r' && *e != '\n') e++;
        char c = *e; *e = 0;
        while (*p == ' ' || *p == '\t') p++;
        char *t = e; while (t > p && (t[-1] == ' ' || t[-1] == '\t')) *--t = 0;
        if (*p && *p != ';') {
            MultiByteToWideChar(CP_UTF8, 0, p, -1, svcs[nsvcs], 64);
            if (!inList(SVC_NEVER, svcs[nsvcs])) nsvcs++;
        }
        p = c ? e + 1 : e;
    }
}

static void saveStopped(void) {
    static WCHAR ms[MAXW * 64 + 2]; int n = 0;
    for (int i = 0; i < nstopped; i++) { lstrcpyW(ms + n, stopped[i]); n += lstrlenW(stopped[i]) + 1; }
    ms[n++] = 0; if (n == 1) ms[n++] = 0;
    HKEY k;
    if (!RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\ZenithOverdrive", 0, 0, 0, KEY_WRITE, 0, &k, 0)) {
        RegSetValueExW(k, L"StoppedServices", 0, REG_MULTI_SZ, (BYTE*)ms, n * 2); RegCloseKey(k);
    }
}

static void stopServices(void) {
    SC_HANDLE scm = OpenSCManagerW(0, 0, SC_MANAGER_CONNECT);
    if (!scm) return;
    BOOL changed = FALSE;
    for (int i = 0; i < nsvcs; i++) {
        SC_HANDLE s = OpenServiceW(scm, svcs[i], (dryLog ? 0 : SERVICE_STOP) | SERVICE_QUERY_STATUS | SERVICE_ENUMERATE_DEPENDENTS);
        if (!s) continue;
        SERVICE_STATUS st;
        DWORD need = 0, cnt = 0;
        // skip if anything running depends on it (stopping would cascade)
        BOOL deps = !EnumDependentServicesW(s, SERVICE_ACTIVE, 0, 0, &need, &cnt) && GetLastError() == ERROR_MORE_DATA;
        if (dryLog) {
            BOOL run = QueryServiceStatus(s, &st) && st.dwCurrentState == SERVICE_RUNNING;
            logw(L"SERVICE     %s: %s\r\n", svcs[i], deps ? L"skip (has dependents)" : run ? L"would stop" : L"not running");
            CloseServiceHandle(s); continue;
        }
        if (!deps && QueryServiceStatus(s, &st) && st.dwCurrentState == SERVICE_RUNNING &&
            (st.dwControlsAccepted & SERVICE_ACCEPT_STOP) && ControlService(s, SERVICE_CONTROL_STOP, &st)) {
            int j; for (j = 0; j < nstopped; j++) if (!lstrcmpiW(stopped[j], svcs[i])) break;
            if (j == nstopped && nstopped < MAXW) { lstrcpyW(stopped[nstopped++], svcs[i]); changed = TRUE; }
        }
        CloseServiceHandle(s);
    }
    CloseServiceHandle(scm);
    if (changed) saveStopped();
}

static void restoreServices(void) {
    HKEY k; static WCHAR ms[MAXW * 64 + 2]; DWORD sz = sizeof ms - 4;
    if (!RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\ZenithOverdrive", 0, KEY_READ, &k)) {
        if (RegQueryValueExW(k, L"StoppedServices", 0, 0, (BYTE*)ms, &sz)) sz = 0;
        RegCloseKey(k);
    } else sz = 0;
    ms[sz / 2] = 0; ms[sz / 2 + 1] = 0;
    SC_HANDLE scm = OpenSCManagerW(0, 0, SC_MANAGER_CONNECT);
    if (scm) {
        for (WCHAR *p = ms; *p; p += lstrlenW(p) + 1) {
            SC_HANDLE s = OpenServiceW(scm, p, SERVICE_START);
            if (s) { StartServiceW(s, 0, 0); CloseServiceHandle(s); }
        }
        CloseServiceHandle(scm);
    }
    nstopped = 0; saveStopped();
}

static void updateTip(void) {
    wsprintfW(nid.szTip, gaming ? L"ZenithOverdrive: GAMING (%lu closed)" : L"ZenithOverdrive: Normal", killed);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

static void scan(BOOL initial) {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (s == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe = { sizeof pe };
    ncur = 0;
    for (BOOL ok = Process32FirstW(s, &pe); ok && ncur < MAXP; ok = Process32NextW(s, &pe)) {
        Cur *c = &cur[ncur++];
        c->pid = pe.th32ProcessID; c->ppid = pe.th32ParentProcessID;
        lstrcpynW(c->name, pe.szExeFile, 64);
        int k = findKnown(c->pid);
        c->st = (k >= 0 && known[k].ppid == c->ppid) ? known[k].st : S_NONE;
        c->root = (k >= 0) ? known[k].root : 0;
    }
    CloseHandle(s);
    DWORD before = killed;
    for (int i = 0; i < ncur; i++) {
        if (decide(i, initial, 0) != S_DEAD) continue;
        HANDLE h = 0;
        if (dryLog) {
            WCHAR path[MAX_PATH] = L"?"; DWORD n = MAX_PATH;
            BOOL ok = safeToKill(cur[i].pid, &h);
            if (h) QueryFullProcessImageNameW(h, 0, path, &n);
            logw(L"%s  %s (pid %lu)  %s\r\n", ok ? L"WOULD KILL" : L"PROTECTED ", cur[i].name, cur[i].pid, path);
            if (h) CloseHandle(h);
            continue;
        }
        if (safeToKill(cur[i].pid, &h) && TerminateProcess(h, 0)) killed++;
        else cur[i].st = S_IGNORE;                          // system/protected: leave it
        if (h) CloseHandle(h);
    }
    nknown = 0;                                             // remember survivors only
    for (int i = 0; i < ncur; i++) {
        if (cur[i].st == S_DEAD) continue;
        known[nknown].pid = cur[i].pid; known[nknown].ppid = cur[i].ppid;
        known[nknown].root = cur[i].root; known[nknown++].st = cur[i].st;
    }
    if (killed != before) updateTip();
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
}

// ---- Close All: back to a clean desktop.
static const WCHAR *CLOSEABLE_SAFE[] = {                    // Windows apps you open yourself
    L"notepad.exe", L"Taskmgr.exe", L"SystemSettings.exe", L"WindowsTerminal.exe",
    L"ApplicationFrameHost.exe", L"SnippingTool.exe", 0 };
static int nclosed;
static BOOL CALLBACK closeWin(HWND w, LPARAM l) {
    (void)l;
    if (!IsWindowVisible(w) || GetWindow(w, GW_OWNER)) return TRUE;
    if (GetWindowLongW(w, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return TRUE;
    DWORD cloaked = 0; DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
    if (cloaked) return TRUE;
    DWORD pid; GetWindowThreadProcessId(w, &pid);
    if (pid == myPid) return TRUE;
    WCHAR cls[64]; GetClassNameW(w, cls, 64);
    WCHAR name[MAX_PATH] = L""; HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (h) { DWORD n = MAX_PATH; QueryFullProcessImageNameW(h, 0, name, &n); CloseHandle(h); }
    WCHAR *base = name; for (WCHAR *p = name; *p; p++) if (*p == L'\\') base = p + 1;
    if (!lstrcmpiW(base, L"explorer.exe")) { if (lstrcmpW(cls, L"CabinetWClass")) return TRUE; }  // folders only, never the desktop/taskbar
    else if (inList(SAFE, base) && !inList(CLOSEABLE_SAFE, base)) return TRUE;
    if (dryLog) logw(L"WOULD CLOSE WINDOW  %s  [%s]\r\n", base, cls);
    else PostMessageW(w, WM_CLOSE, 0, 0);
    nclosed++;
    return TRUE;
}
static void closeAll(void) {
    if (!dryLog && !noConfirm && MessageBoxW(0, L"Close every app and go back to a clean desktop?\n\nUnsaved work in other apps will be lost.",
                               L"ZenithOverdrive", MB_YESNO | MB_ICONWARNING | MB_TOPMOST | MB_SETFOREGROUND) != IDYES) return;
    nclosed = 0;
    EnumWindows(closeWin, 0);
    if (!dryLog) Sleep(3000);                               // let apps close themselves cleanly
    loadConfig();
    ignoreWL = TRUE; nknown = 0; nroots = 0; scan(TRUE); ignoreWL = FALSE;
    if (dryLog) return;
    if (!gaming) nknown = 0;                                // Normal Mode keeps no tracking
    PostMessageW(FindWindowW(L"Shell_TrayWnd", 0), WM_COMMAND, 419, 0);   // minimize what's left
}

static void saveMode(void) {
    HKEY k;
    if (!RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\ZenithOverdrive", 0, 0, 0, KEY_WRITE, 0, &k, 0)) {
        DWORD v = gaming; RegSetValueExW(k, L"Gaming", 0, REG_DWORD, (BYTE*)&v, 4); RegCloseKey(k);
    }
}

static void setMode(BOOL g) {
    gaming = g; killed = 0; nknown = 0; nroots = 0;
    KillTimer(hwnd, TIMER_SCAN);
    if (g) { loadConfig(); loadServices(); stopServices(); scan(TRUE); trimApps(); SetTimer(hwnd, TIMER_SCAN, SCAN_MS, 0); }
    else restoreServices();
    nid.hIcon = g ? icoGame : icoNormal;
    updateTip(); saveMode();
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
}

static DWORD runHidden(const WCHAR *args) {
    WCHAR cmd[1024]; wsprintfW(cmd, L"schtasks.exe %s", args);
    STARTUPINFOW si = { sizeof si }; si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi; DWORD code = 1;
    if (CreateProcessW(0, cmd, 0, 0, FALSE, CREATE_NO_WINDOW, 0, 0, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 10000); GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    }
    return code;
}
// Admin apps can't use the Run key (UAC blocks them), so use a logon task.
static BOOL startupOn(void) { return runHidden(L"/query /tn ZenithOverdrive") == 0; }
static void toggleStartup(void) {
    if (startupOn()) { runHidden(L"/delete /tn ZenithOverdrive /f"); return; }
    WCHAR a[MAX_PATH + 128];
    wsprintfW(a, L"/create /tn ZenithOverdrive /tr \"\\\"%s\\\"\" /sc onlogon /rl highest /f", exe);
    runHidden(a);
}

static void menu(void) {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING | (gaming ? MF_CHECKED : 0), ID_GAMING, L"Gaming Mode\tCtrl+Alt+G");
    AppendMenuW(m, MF_STRING | (!gaming ? MF_CHECKED : 0), ID_NORMAL, L"Normal Mode");
    AppendMenuW(m, MF_SEPARATOR, 0, 0);
    AppendMenuW(m, MF_STRING, ID_CLOSEALL, L"Close All (clean desktop)");
    AppendMenuW(m, MF_SEPARATOR, 0, 0);
    AppendMenuW(m, MF_STRING, ID_EDIT, L"Edit app whitelist...");
    AppendMenuW(m, MF_STRING, ID_EDITSVC, L"Edit services to stop...");
    AppendMenuW(m, MF_STRING | (startupOn() ? MF_CHECKED : 0), ID_STARTUP, L"Start with Windows");
    AppendMenuW(m, MF_SEPARATOR, 0, 0);
    AppendMenuW(m, MF_STRING, ID_EXIT, L"Exit");
    POINT p; GetCursorPos(&p); SetForegroundWindow(hwnd);
    TrackPopupMenu(m, TPM_RIGHTBUTTON, p.x, p.y, 0, hwnd, 0);
    DestroyMenu(m);
}

static LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_TIMER: {
        static int tick; scan(FALSE);
        if (++tick % 10 == 0) stopServices();               // keep them stopped
        if (tick % 30 == 0) trimApps();
        return 0; }
    case WM_HOTKEY: setMode(!gaming); return 0;
    case WM_TRAY:
        if (LOWORD(l) == WM_RBUTTONUP) menu();
        else if (LOWORD(l) == WM_LBUTTONDBLCLK) setMode(!gaming);
        return 0;
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case ID_GAMING: setMode(TRUE); break;
        case ID_NORMAL: setMode(FALSE); break;
        case ID_EDIT: loadConfig(); ShellExecuteW(0, L"open", L"notepad.exe", cfg, 0, SW_SHOW); break;
        case ID_CLOSEALL: closeAll(); break;
        case ID_EDITSVC: loadServices(); ShellExecuteW(0, L"open", L"notepad.exe", svcCfg, 0, SW_SHOW); break;
        case ID_STARTUP: toggleStartup(); break;
        case ID_EXIT: if (gaming) restoreServices(); DestroyWindow(h); break;
        }
        return 0;
    case WM_ENDSESSION: if (w && gaming) restoreServices(); return 0;
    case WM_DESTROY: Shell_NotifyIconW(NIM_DELETE, &nid); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE hp, LPWSTR cmd, int show) {
    (void)hp; (void)cmd; (void)show;
    myPid = GetCurrentProcessId(); ProcessIdToSessionId(myPid, &mySession);
    GetModuleFileNameW(0, exe, MAX_PATH);
    lstrcpyW(cfg, exe);
    lstrcpyW(svcCfg, exe);
    for (WCHAR *p = cfg + lstrlenW(cfg); p > cfg; p--) if (p[-1] == L'\\') { lstrcpyW(p, L"whitelist.txt"); break; }
    for (WCHAR *p = svcCfg + lstrlenW(svcCfg); p > svcCfg; p--) if (p[-1] == L'\\') { lstrcpyW(p, L"services.txt"); break; }
    winDirLen = GetSystemWindowsDirectoryW(winDir, MAX_PATH);
    if (winDirLen && winDir[winDirLen - 1] != L'\\') { winDir[winDirLen++] = L'\\'; winDir[winDirLen] = 0; }

    if (wcsstr(GetCommandLineW(), L"--dry-run")) {         // test: log what Gaming Mode would do
        WCHAR lp[MAX_PATH]; lstrcpyW(lp, cfg);
        for (WCHAR *p = lp + lstrlenW(lp); p > lp; p--) if (p[-1] == L'\\') { lstrcpyW(p, L"dry-run.log"); break; }
        dryLog = CreateFileW(lp, GENERIC_WRITE, FILE_SHARE_READ, 0, CREATE_ALWAYS, 0, 0);
        loadConfig(); loadServices(); stopServices(); scan(TRUE);
        CloseHandle(dryLog); return 0;
    }
    if (wcsstr(GetCommandLineW(), L"--close-all-dry")) {    // test: log what Close All would do
        WCHAR lp[MAX_PATH]; lstrcpyW(lp, cfg);
        for (WCHAR *p = lp + lstrlenW(lp); p > lp; p--) if (p[-1] == L'\\') { lstrcpyW(p, L"close-all-dry.log"); break; }
        dryLog = CreateFileW(lp, GENERIC_WRITE, FILE_SHARE_READ, 0, CREATE_ALWAYS, 0, 0);
        closeAll(); CloseHandle(dryLog); return 0;
    }
    if (wcsstr(GetCommandLineW(), L"--close-all")) {        // e.g. a desktop shortcut; --yes skips the prompt
        noConfirm = wcsstr(GetCommandLineW(), L"--yes") != 0;
        closeAll(); return 0;
    }
    if (wcsstr(GetCommandLineW(), L"--trim-now")) { loadConfig(); trimApps(); return 0; }
    if (CreateMutexW(0, TRUE, L"ZenithOverdrive.Single") && GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    WNDCLASSW wc = {0}; wc.lpfnWndProc = proc; wc.hInstance = hi; wc.lpszClassName = L"ZenithOverdrive";
    RegisterClassW(&wc);
    hwnd = CreateWindowW(wc.lpszClassName, L"ZenithOverdrive", 0, 0, 0, 0, 0, HWND_MESSAGE, 0, hi, 0);

    nid.cbSize = sizeof nid; nid.hWnd = hwnd; nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP; nid.uCallbackMessage = WM_TRAY;
    int sm = GetSystemMetrics(SM_CXSMICON);
    icoGame = (HICON)LoadImageW(hi, MAKEINTRESOURCEW(1), IMAGE_ICON, sm, sm, 0);
    icoNormal = (HICON)LoadImageW(hi, MAKEINTRESOURCEW(2), IMAGE_ICON, sm, sm, 0);
    nid.hIcon = icoNormal;
    Shell_NotifyIconW(NIM_ADD, &nid);
    RegisterHotKey(hwnd, ID_HOTKEY, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'G');

    HKEY k; DWORD v = 0, sz = 4;
    if (!RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\ZenithOverdrive", 0, KEY_READ, &k)) {
        RegQueryValueExW(k, L"Gaming", 0, 0, (BYTE*)&v, &sz); RegCloseKey(k);
    }
    setMode(v != 0);

    MSG m;
    while (GetMessageW(&m, 0, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    return 0;
}
