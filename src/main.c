// ZenithOverdrive - tiny tray app. Gaming Mode kills everything non-essential
// in your session and keeps it dead unless YOU launch it. Normal Mode = hands off.
// Pure Win32 + C, no runtime, ~1 MB RAM. Runs as admin but refuses to touch
// anything in C:\Windows, OS-critical processes, other sessions, or core services.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <winsvc.h>
#include <wchar.h>
#include <dwmapi.h>
#include <psapi.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>

#define WM_TRAY     (WM_APP + 1)
#define ID_GAMING   1
#define ID_NORMAL   2
#define ID_EDIT     3
#define ID_STARTUP  4
#define ID_EXIT     5
#define ID_HOTKEY   6
#define ID_EDITSVC  7
#define ID_CLOSEALL 8
#define ID_UI       9
#define ID_UIHOT    10
#define TIMER_AUTO  2
#define AUTO_MS     3000
#define OD_VERSION  L"1.2.5"                                // the only place; release.ps1 checks it against the release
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
static WCHAR pf[MAX_PATH], pf86[MAX_PATH], pfExe[MAX_PATH];  // both Program Files\, and the copy in there that Windows starts at sign-in
static WCHAR dir[MAX_PATH], setCfg[MAX_PATH], gameCfg[MAX_PATH], statusPath[MAX_PATH];
static HANDLE hQuiet;                                       // Local\ZenithGamingMode: set while gaming, so Zenith apps go quiet
static BOOL autoOn, toldZenith; static DWORD since, autoIdle;
static unsigned long long freedBytes;
typedef struct { WCHAR name[64]; DWORD mb, t; } Gone; static Gone gone[32]; static int ngone, gonePos;
// settings.ini (written by the ZenithOverdrive app; all optional)
static struct { int keepTracker, keepClipper, closeZenith, quiet, autoGaming, notify; UINT gMod, gKey, uMod, uKey; } S = { 1, 1, 1, 1, 1, 1, MOD_CONTROL | MOD_ALT, 'G', MOD_CONTROL | MOD_ALT, 'O' };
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

// Zenith apps. Overdrive itself, the Hub and its own window always stay. The Tracker and ZenithClipper stay by
// default (you want plays and clips while gaming). Other Zenith apps close in Gaming Mode unless you turn that off.
static const WCHAR *ZEN_SELF[] = { L"ZenithOverdrive.exe", L"ZenithOverdrive-UI.exe", L"zenithoverdrive-ui.exe", L"ZenithHub.exe", L"zenith-hub.exe", 0 };
static const WCHAR *ZEN_TRACKER[] = { L"ZenithTracker.exe", L"zenith-tracker.exe", 0 };
static const WCHAR *ZEN_CLIPPER[] = { L"ZenithClipper.exe", L"ZenithClipper.Recorder.exe", L"ZenithClipper.Gui.exe", 0 };
static BOOL isZenith(const WCHAR *n) { return CompareStringOrdinal(n, 6, L"zenith", 6, TRUE) == CSTR_EQUAL; }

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

// "Ctrl+Alt+G" style keys
static void parseKey(const char *v, UINT *mod, UINT *key) {
    UINT m = 0, k = 0; char t[32]; int n = 0;
    for (const char *p = v;; p++) {
        if (*p == '+' || !*p) { t[n] = 0;
            if (!lstrcmpiA(t, "ctrl")) m |= MOD_CONTROL; else if (!lstrcmpiA(t, "alt")) m |= MOD_ALT; else if (!lstrcmpiA(t, "shift")) m |= MOD_SHIFT; else if (!lstrcmpiA(t, "win")) m |= MOD_WIN;
            else if (n == 1) k = (UINT)(t[0] >= 'a' && t[0] <= 'z' ? t[0] - 32 : t[0]);
            else if ((t[0] == 'F' || t[0] == 'f') && n <= 3) { int f = atoi(t + 1); if (f >= 1 && f <= 24) k = VK_F1 + f - 1; }
            n = 0; if (!*p) break; }
        else if (*p != ' ' && n < 31) t[n++] = *p;
    }
    if (m && k) { *mod = m; *key = k; }
}
static void loadSettings(void) {
    HANDLE f = CreateFileW(setCfg, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
    if (f == INVALID_HANDLE_VALUE) return;
    static char buf[4096]; DWORD r = 0; ReadFile(f, buf, sizeof buf - 1, &r, 0); CloseHandle(f); buf[r] = 0;
    for (char *p = buf; *p;) {
        char *e = p; while (*e && *e != '\r' && *e != '\n') e++;
        char c = *e; *e = 0; char *eq = p; while (*eq && *eq != '=') eq++;
        if (*eq && *p != ';' && *p != '[') { *eq = 0; char *v = eq + 1; int b = *v == '1' || !lstrcmpiA(v, "true");
            if (!lstrcmpiA(p, "KeepTracker")) S.keepTracker = b; else if (!lstrcmpiA(p, "KeepClipper")) S.keepClipper = b;
            else if (!lstrcmpiA(p, "CloseOtherZenithApps")) S.closeZenith = b; else if (!lstrcmpiA(p, "QuietZenithApps")) S.quiet = b;
            else if (!lstrcmpiA(p, "AutoGamingMode")) S.autoGaming = b; else if (!lstrcmpiA(p, "Notifications")) S.notify = b;
            else if (!lstrcmpiA(p, "GamingHotkey")) parseKey(v, &S.gMod, &S.gKey); else if (!lstrcmpiA(p, "AppHotkey")) parseKey(v, &S.uMod, &S.uKey); }
        p = c ? e + 1 : e;
    }
}
// Games that switch Gaming Mode on by themselves when they start (games.txt, one .exe per line)
static WCHAR games[MAXW][64]; static int ngames;
static void loadGames(void) {
    ngames = 0; HANDLE f = CreateFileW(gameCfg, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
    if (f == INVALID_HANDLE_VALUE) return;
    static char buf[8192]; DWORD r = 0; ReadFile(f, buf, sizeof buf - 1, &r, 0); CloseHandle(f); buf[r] = 0;
    for (char *p = buf; *p && ngames < MAXW;) {
        char *e = p; while (*e && *e != '\r' && *e != '\n') e++;
        char c = *e; *e = 0; while (*p == ' ') p++;
        if (*p && *p != ';') { MultiByteToWideChar(CP_UTF8, 0, p, -1, games[ngames], 64); games[ngames++][63] = 0; }
        p = c ? e + 1 : e;
    }
}
static WCHAR stopped[MAXW][64]; static int nstopped;
static BOOL under(const WCHAR *p, const WCHAR *folder) {
    int n = lstrlenW(folder); return n && lstrlenW(p) >= n && CompareStringOrdinal(p, n, folder, n, TRUE) == CSTR_EQUAL;
}
static BOOL guarded(const WCHAR *p) { return under(p, pf) || under(p, pf86); }   // only an admin can change what's in there
// Opens a file this app writes. It runs as admin in a folder anybody can change, so a link put there could lead the
// writing to a file that belongs to Windows: what opened has to be a plain file of its own, with the name asked for
static HANDLE openOut(const WCHAR *path) {
    HANDLE f = CreateFileW(path, GENERIC_WRITE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ, 0, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, 0);
    if (f == INVALID_HANDLE_VALUE) return f;
    static WCHAR real[1024]; BY_HANDLE_FILE_INFORMATION i; const WCHAR *name = path, *got = real;
    DWORD n = GetFinalPathNameByHandleW(f, real, 1024, 0);
    for (const WCHAR *p = path; *p; p++) if (*p == L'\\') name = p + 1;
    if (n && n < 1024) for (const WCHAR *p = real; *p; p++) if (*p == L'\\') got = p + 1;
    if (!n || n >= 1024 || lstrcmpiW(name, got) || !GetFileInformationByHandle(f, &i) || i.nNumberOfLinks > 1 ||
        (i.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) || !SetEndOfFile(f)) { CloseHandle(f); return INVALID_HANDLE_VALUE; }
    return f;
}
// status.json: what the ZenithOverdrive app shows (mode, what was closed, RAM freed, services stopped)
static void jstr(char **o, const WCHAR *w) {
    char u[256]; WideCharToMultiByte(CP_UTF8, 0, w, -1, u, sizeof u, 0, 0); *(*o)++ = '"';
    for (char *p = u; *p; p++) { if (*p == '"' || *p == '\\') *(*o)++ = '\\'; *(*o)++ = *p; } *(*o)++ = '"';
}
static void writeStatus(void) {
    static char b[16384]; char *o = b;
    o += wsprintfA(o, "{\"version\":\"%ls\",\"gaming\":%d,\"auto\":%d,\"since\":%lu,\"closed\":%lu,\"freedMB\":%lu,\"recent\":[",
        OD_VERSION, gaming, autoOn, since, killed, (DWORD)(freedBytes >> 20));
    for (int i = 0; i < ngone; i++) { Gone *g = &gone[(gonePos - 1 - i + 32) % 32]; if (i) *o++ = ',';
        o += wsprintfA(o, "{\"name\":"); jstr(&o, g->name); o += wsprintfA(o, ",\"mb\":%lu,\"t\":%lu}", g->mb, g->t); }
    o += wsprintfA(o, "],\"stopped\":[");
    for (int i = 0; i < nstopped; i++) { if (i) *o++ = ','; jstr(&o, stopped[i]); }
    o += wsprintfA(o, "]}");
    HANDLE f = openOut(statusPath);
    DWORD w; if (f != INVALID_HANDLE_VALUE) { WriteFile(f, b, (DWORD)(o - b), &w, 0); CloseHandle(f); }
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
            MultiByteToWideChar(CP_UTF8, 0, p, -1, wl[nwl], 64); wl[nwl++][63] = 0;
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
    if (inList(ZEN_SELF, c->name) || (S.keepTracker && inList(ZEN_TRACKER, c->name)) ||
        (S.keepClipper && inList(ZEN_CLIPPER, c->name)) || (!S.closeZenith && isZenith(c->name)))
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
            MultiByteToWideChar(CP_UTF8, 0, p, -1, svcs[nsvcs], 64); svcs[nsvcs][63] = 0;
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
        PROCESS_MEMORY_COUNTERS pmc = { sizeof pmc }; SIZE_T ws = 0;
        if (safeToKill(cur[i].pid, &h)) { if (K32GetProcessMemoryInfo(h, &pmc, sizeof pmc)) ws = pmc.WorkingSetSize; }
        if (h && TerminateProcess(h, 0)) {
            killed++; freedBytes += ws;
            Gone *g = &gone[gonePos]; lstrcpynW(g->name, cur[i].name, 64); g->mb = (DWORD)(ws >> 20); g->t = (DWORD)time(0);
            gonePos = (gonePos + 1) % 32; if (ngone < 32) ngone++;
            if (isZenith(cur[i].name) && !toldZenith && S.notify) {
                toldZenith = TRUE; nid.uFlags |= NIF_INFO; nid.dwInfoFlags = NIIF_INFO;
                lstrcpyW(nid.szInfoTitle, L"Zenith apps closed for gaming");
                lstrcpyW(nid.szInfo, L"Zenith apps you weren't using were closed. Choose which ones stay open in ZenithOverdrive, under Zenith apps.");
                Shell_NotifyIconW(NIM_MODIFY, &nid); nid.uFlags &= ~NIF_INFO;
            }
        }
        else cur[i].st = S_IGNORE;                          // system/protected: leave it
        if (h) CloseHandle(h);
    }
    nknown = 0;                                             // remember survivors only
    for (int i = 0; i < ncur; i++) {
        if (cur[i].st == S_DEAD) continue;
        known[nknown].pid = cur[i].pid; known[nknown].ppid = cur[i].ppid;
        known[nknown].root = cur[i].root; known[nknown++].st = cur[i].st;
    }
    if (killed != before) { updateTip(); writeStatus(); }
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
    gaming = g; killed = 0; nknown = 0; nroots = 0; freedBytes = 0; ngone = gonePos = 0; toldZenith = FALSE; since = (DWORD)time(0);
    if (!g) autoOn = FALSE;
    loadSettings();
    // Tell Zenith apps to go quiet (pause scans, downloads, image caching) while gaming
    if (hQuiet) { if (g && S.quiet) SetEvent(hQuiet); else ResetEvent(hQuiet); }
    HKEY zk; if (!RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Zenith", 0, 0, 0, KEY_WRITE, 0, &zk, 0)) { DWORD q = g && S.quiet; RegSetValueExW(zk, L"GamingMode", 0, REG_DWORD, (BYTE*)&q, 4); RegCloseKey(zk); }
    KillTimer(hwnd, TIMER_SCAN);
    if (g) { loadConfig(); loadServices(); stopServices(); scan(TRUE); trimApps(); SetTimer(hwnd, TIMER_SCAN, SCAN_MS, 0); }
    else restoreServices();
    nid.hIcon = g ? icoGame : icoNormal;
    updateTip(); saveMode(); writeStatus();
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
}

static DWORD runHidden(const WCHAR *args) {
    WCHAR sys[MAX_PATH], cmd[1024];                         // by its full path: a schtasks.exe next to this one is not Windows' own
    if (!GetSystemDirectoryW(sys, MAX_PATH)) return 1;
    wsprintfW(cmd, L"\"%s\\schtasks.exe\" %s", sys, args);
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
// A copy keeps the size and the time of the original (some USB drives only know the time to two seconds)
static BOOL sameFile(const WCHAR *a, const WCHAR *b) {
    WIN32_FILE_ATTRIBUTE_DATA x, y;
    if (!GetFileAttributesExW(a, GetFileExInfoStandard, &x) || !GetFileAttributesExW(b, GetFileExInfoStandard, &y)) return FALSE;
    LONGLONG d = ((LONGLONG)x.ftLastWriteTime.dwHighDateTime << 32 | x.ftLastWriteTime.dwLowDateTime) - ((LONGLONG)y.ftLastWriteTime.dwHighDateTime << 32 | y.ftLastWriteTime.dwLowDateTime);
    return x.nFileSizeLow == y.nFileSizeLow && d > -20000000 && d < 20000000;
}
// That task starts this program as admin without asking, so the file it starts has to be one only an admin can change.
// Anything running on the PC could swap the exe in Downloads or AppData and be admin at the next sign-in. So a copy goes
// into Program Files for Windows to start; settings and the window stay in the folder you keep them in (Home).
static BOOL startAtLogon(void) {
    const WCHAR *at = exe; WCHAR a[MAX_PATH + 128];
    if (!*pf) return FALSE;
    if (!guarded(exe)) {
        WCHAR d[MAX_PATH], old[MAX_PATH]; HKEY k;
        lstrcpyW(d, pfExe); *wcsrchr(d, L'\\') = 0; CreateDirectoryW(d, 0);
        wsprintfW(old, L"%s.old", pfExe); DeleteFileW(old); MoveFileW(pfExe, old);   // the running one can be renamed, not replaced
        if (!CopyFileW(exe, pfExe, FALSE)) { MoveFileW(old, pfExe); return FALSE; }
        DeleteFileW(old);
        if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"Software\\ZenithOverdrive", 0, 0, 0, KEY_WRITE, 0, &k, 0)) return FALSE;
        LSTATUS bad = RegSetValueExW(k, L"Home", 0, REG_SZ, (BYTE*)dir, (lstrlenW(dir) + 1) * sizeof(WCHAR)); RegCloseKey(k);
        if (bad) return FALSE;
        at = pfExe;
    }
    wsprintfW(a, L"/create /tn ZenithOverdrive /tr \"\\\"%s\\\"\" /sc onlogon /rl highest /f", at);
    return runHidden(a) == 0;
}
static void toggleStartup(void) {
    if (!startupOn()) { startAtLogon(); return; }
    runHidden(L"/delete /tn ZenithOverdrive /f");
    if (lstrcmpiW(exe, pfExe)) DeleteFileW(pfExe);
}

// What this app opens for you runs as you, not as admin: the window's exe sits in a folder anybody can change.
// Kept in Program Files it's safe as it is, and there it needs the rights to save its settings.
static void openAs(const WCHAR *app, const WCHAR *file) {
    WCHAR cmd[2 * MAX_PATH + 8], q[MAX_PATH + 4] = L"";
    if (file) wsprintfW(q, L"\"%s\"", file);
    if (guarded(dir)) { ShellExecuteW(0, L"open", app, *q ? q : 0, dir, SW_SHOWNORMAL); return; }
    wsprintfW(cmd, L"\"%s\" %s", app, q);
    BOOL ok = FALSE; DWORD pid = 0; HANDLE p = 0, t = 0, mine = 0;
    GetWindowThreadProcessId(GetShellWindow(), &pid);       // the desktop's own rights
    if (pid) p = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (p && OpenProcessToken(p, TOKEN_DUPLICATE, &t) && DuplicateTokenEx(t, TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY |
            TOKEN_ADJUST_DEFAULT | TOKEN_ADJUST_SESSIONID, 0, SecurityImpersonation, TokenPrimary, &mine)) {
        STARTUPINFOW si = { sizeof si }; PROCESS_INFORMATION pi;
        ok = CreateProcessWithTokenW(mine, 0, app, cmd, 0, 0, dir, &si, &pi);
        if (ok) { AllowSetForegroundWindow(pi.dwProcessId); CloseHandle(pi.hProcess); CloseHandle(pi.hThread); }
    }
    if (mine) CloseHandle(mine);
    if (t) CloseHandle(t);
    if (p) CloseHandle(p);
    if (!ok) {                                              // Explorer starts what it's handed with its own rights
        WCHAR ex[MAX_PATH]; wsprintfW(ex, L"%sexplorer.exe", winDir); wsprintfW(cmd, L"\"%s\"", file ? file : app);
        ShellExecuteW(0, L"open", ex, cmd, dir, SW_SHOWNORMAL);
    }
}

// The ZenithOverdrive app: only runs while it's open, so it costs nothing the rest of the time
static void openUI(void) {
    WCHAR ui[MAX_PATH]; wsprintfW(ui, L"%sZenithOverdrive-UI.exe", dir);
    if (GetFileAttributesW(ui) == INVALID_FILE_ATTRIBUTES) { MessageBoxW(0, L"ZenithOverdrive-UI.exe isn't next to ZenithOverdrive.exe. Download both from the latest release.", L"ZenithOverdrive", MB_ICONINFORMATION | MB_TOPMOST); return; }
    openAs(ui, 0);
}
static void openNotes(const WCHAR *file) { WCHAR n[MAX_PATH]; wsprintfW(n, L"%snotepad.exe", winDir); openAs(n, file); }
static void registerKeys(void) {
    UnregisterHotKey(hwnd, ID_HOTKEY); UnregisterHotKey(hwnd, ID_UIHOT);
    RegisterHotKey(hwnd, ID_HOTKEY, S.gMod | MOD_NOREPEAT, S.gKey);
    RegisterHotKey(hwnd, ID_UIHOT, S.uMod | MOD_NOREPEAT, S.uKey);
}
// Auto Gaming Mode: a game from games.txt starts -> Gaming Mode; all of them closed for a while -> back to Normal
static void autoCheck(void) {
    if (!S.autoGaming || !ngames || (gaming && !autoOn)) return;
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0); if (s == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe = { sizeof pe }; BOOL found = FALSE;
    for (BOOL ok = Process32FirstW(s, &pe); ok && !found; ok = Process32NextW(s, &pe))
        for (int i = 0; i < ngames; i++) if (!lstrcmpiW(games[i], pe.szExeFile)) { found = TRUE; break; }
    CloseHandle(s);
    if (found && !gaming) { setMode(TRUE); autoOn = TRUE; autoIdle = 0; writeStatus(); }
    else if (!found && autoOn && (autoIdle += AUTO_MS) >= 15000) setMode(FALSE);
    else if (found) autoIdle = 0;
}

// The menu shows the shortcuts as they are set, not as they came
static WCHAR *keyText(WCHAR *t, const WCHAR *what, UINT m, UINT k) {
    WCHAR c[8]; if (k >= VK_F1 && k <= VK_F24) wsprintfW(c, L"F%u", k - VK_F1 + 1); else { c[0] = (WCHAR)k; c[1] = 0; }
    wsprintfW(t, L"%s%s%s%s%s%s", what, m & MOD_CONTROL ? L"Ctrl+" : L"", m & MOD_ALT ? L"Alt+" : L"", m & MOD_SHIFT ? L"Shift+" : L"", m & MOD_WIN ? L"Win+" : L"", c);
    return t;
}

static void menu(void) {
    HMENU m = CreatePopupMenu(); WCHAR t[96];
    AppendMenuW(m, MF_STRING | MF_DEFAULT, ID_UI, keyText(t, L"Open ZenithOverdrive\t", S.uMod, S.uKey));
    AppendMenuW(m, MF_SEPARATOR, 0, 0);
    AppendMenuW(m, MF_STRING | (gaming ? MF_CHECKED : 0), ID_GAMING, keyText(t, L"Gaming Mode\t", S.gMod, S.gKey));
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
        if (w == TIMER_AUTO) { autoCheck(); return 0; }
        static int tick; scan(FALSE);
        if (++tick % 10 == 0) stopServices();               // keep them stopped
        if (tick % 30 == 0) trimApps();
        return 0; }
    case WM_HOTKEY: if (w == ID_UIHOT) openUI(); else { setMode(!gaming); autoOn = FALSE; } return 0;
    case WM_COPYDATA: {                                    // commands from the ZenithOverdrive app
        COPYDATASTRUCT *cd = (COPYDATASTRUCT*)l;
        switch (cd->dwData) {
        case 1: setMode(TRUE); break;
        case 2: setMode(FALSE); break;
        case 3: loadSettings(); loadGames(); registerKeys(); if (gaming) { loadConfig(); loadServices(); } writeStatus(); break;
        case 4: noConfirm = TRUE; closeAll(); noConfirm = FALSE; writeStatus(); break;
        case 5: loadConfig(); trimApps(); break;
        case 7: toggleStartup(); break;
        case 6: { WCHAR lp[MAX_PATH]; wsprintfW(lp, L"%sdry-run.log", dir);
            if ((dryLog = openOut(lp)) == INVALID_HANDLE_VALUE) { dryLog = 0; break; }   // without a log it would act for real
            BOOL g = gaming; DWORD k = killed; int nk = nknown, nr = nroots;
            loadConfig(); loadServices(); stopServices(); nknown = 0; nroots = 0; scan(TRUE);
            CloseHandle(dryLog); dryLog = 0; gaming = g; killed = k; nknown = nk; nroots = nr; break; }
        }
        return TRUE; }
    case WM_TRAY:
        if (LOWORD(l) == WM_RBUTTONUP) menu();
        else if (LOWORD(l) == WM_LBUTTONDBLCLK) openUI();
        return 0;
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case ID_GAMING: setMode(TRUE); break;
        case ID_NORMAL: setMode(FALSE); break;
        case ID_UI: openUI(); break;
        case ID_EDIT: loadConfig(); openNotes(cfg); break;
        case ID_CLOSEALL: closeAll(); break;
        case ID_EDITSVC: loadServices(); openNotes(svcCfg); break;
        case ID_STARTUP: toggleStartup(); break;
        case ID_EXIT: if (gaming) restoreServices(); DestroyWindow(h); break;
        }
        return 0;
    case WM_ENDSESSION: if (w && gaming) restoreServices(); return 0;
    case WM_DESTROY: Shell_NotifyIconW(NIM_DELETE, &nid); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

// Crash reports: if the tray app ever crashes, write what happened next to it; the settings app offers to send it
static LONG WINAPI onCrash(EXCEPTION_POINTERS *ep) {
    WCHAR p[MAX_PATH]; wsprintfW(p, L"%scrash-core.json", dir);
    HANDLE h = openOut(p);
    if (h != INVALID_HANDLE_VALUE) {
        char b[512]; HMODULE m = 0; char mod[MAX_PATH] = "?";
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)ep->ExceptionRecord->ExceptionAddress, &m);
        if (m) { GetModuleFileNameA(m, mod, MAX_PATH); char *s = strrchr(mod, '\\'); if (s) memmove(mod, s + 1, strlen(s)); }
        int n = wsprintfA(b, "{\"code\":\"0x%08lX\",\"module\":\"%s\",\"offset\":\"0x%lX\",\"gaming\":%d,\"version\":\"%ls\"}", ep->ExceptionRecord->ExceptionCode, mod,
            (unsigned long)((ULONG_PTR)ep->ExceptionRecord->ExceptionAddress - (ULONG_PTR)m), gaming ? 1 : 0, OD_VERSION);
        DWORD w; WriteFile(h, b, n, &w, 0); CloseHandle(h);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE hp, LPWSTR cmd, int show) {
    (void)hp; (void)cmd; (void)show;
    myPid = GetCurrentProcessId(); ProcessIdToSessionId(myPid, &mySession);
    GetModuleFileNameW(0, exe, MAX_PATH);
    if (SHGetFolderPathW(0, CSIDL_PROGRAM_FILES, 0, 0, pf) == S_OK && lstrlenW(pf) < 200) { lstrcatW(pf, L"\\"); wsprintfW(pfExe, L"%sZenithOverdrive\\ZenithOverdrive.exe", pf); } else *pf = 0;
    if (SHGetFolderPathW(0, CSIDL_PROGRAM_FILESX86, 0, 0, pf86) == S_OK && lstrlenW(pf86) < 200) lstrcatW(pf86, L"\\"); else *pf86 = 0;
    lstrcpyW(dir, exe); for (WCHAR *p = dir + lstrlenW(dir); p > dir; p--) if (p[-1] == L'\\') { *p = 0; break; }
    // Held open for as long as this runs, so it can't be renamed: what goes into Program Files is this very file
    if (!guarded(exe)) CreateFileW(exe, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
    BOOL atLogon = *pf && !lstrcmpiW(exe, pfExe);           // the copy Windows starts: everything else is in the folder it came from
    if (atLogon) { WCHAR h[MAX_PATH]; DWORD sz = sizeof h; if (!RegGetValueW(HKEY_LOCAL_MACHINE, L"Software\\ZenithOverdrive", L"Home", RRF_RT_REG_SZ, 0, h, &sz) && *h) lstrcpyW(dir, h); }
    wsprintfW(cfg, L"%swhitelist.txt", dir); wsprintfW(svcCfg, L"%sservices.txt", dir);
    wsprintfW(setCfg, L"%ssettings.ini", dir); wsprintfW(gameCfg, L"%sgames.txt", dir); wsprintfW(statusPath, L"%sstatus.json", dir);
    SetUnhandledExceptionFilter(onCrash);
    winDirLen = GetSystemWindowsDirectoryW(winDir, MAX_PATH);
    if (winDirLen && winDir[winDirLen - 1] != L'\\') { winDir[winDirLen++] = L'\\'; winDir[winDirLen] = 0; }

    if (wcsstr(GetCommandLineW(), L"--dry-run")) {         // test: log what Gaming Mode would do
        WCHAR lp[MAX_PATH]; lstrcpyW(lp, cfg);
        for (WCHAR *p = lp + lstrlenW(lp); p > lp; p--) if (p[-1] == L'\\') { lstrcpyW(p, L"dry-run.log"); break; }
        if ((dryLog = openOut(lp)) == INVALID_HANDLE_VALUE) return 1;
        loadConfig(); loadServices(); stopServices(); scan(TRUE);
        CloseHandle(dryLog); return 0;
    }
    if (wcsstr(GetCommandLineW(), L"--close-all-dry")) {    // test: log what Close All would do
        WCHAR lp[MAX_PATH]; lstrcpyW(lp, cfg);
        for (WCHAR *p = lp + lstrlenW(lp); p > lp; p--) if (p[-1] == L'\\') { lstrcpyW(p, L"close-all-dry.log"); break; }
        if ((dryLog = openOut(lp)) == INVALID_HANDLE_VALUE) return 1;
        closeAll(); CloseHandle(dryLog); return 0;
    }
    if (wcsstr(GetCommandLineW(), L"--close-all")) {        // e.g. a desktop shortcut; --yes skips the prompt
        noConfirm = wcsstr(GetCommandLineW(), L"--yes") != 0;
        closeAll(); return 0;
    }
    if (wcsstr(GetCommandLineW(), L"--trim-now")) { loadConfig(); trimApps(); return 0; }
    // Opened by you, and Windows starts another file than this one: an older version, or the way it was before the copy in Program Files
    BOOL fresh = !atLogon && !guarded(exe) && !sameFile(exe, pfExe) && startupOn() && startAtLogon();
    HANDLE one = CreateMutexW(0, TRUE, L"ZenithOverdrive.Single");
    if (one && GetLastError() == ERROR_ALREADY_EXISTS) {    // already running; the new version takes over from the old
        HWND was = fresh ? FindWindowExW(HWND_MESSAGE, 0, L"ZenithOverdrive.Core", 0) : 0;
        if (!was || !PostMessageW(was, WM_COMMAND, ID_EXIT, 0) || WaitForSingleObject(one, 15000) == WAIT_TIMEOUT) return 0;
    }
    WNDCLASSW wc = {0}; wc.lpfnWndProc = proc; wc.hInstance = hi; wc.lpszClassName = L"ZenithOverdrive.Core";
    RegisterClassW(&wc);
    hwnd = CreateWindowW(wc.lpszClassName, L"ZenithOverdrive", 0, 0, 0, 0, 0, HWND_MESSAGE, 0, hi, 0);

    nid.cbSize = sizeof nid; nid.hWnd = hwnd; nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP; nid.uCallbackMessage = WM_TRAY;
    int sm = GetSystemMetrics(SM_CXSMICON);
    icoGame = (HICON)LoadImageW(hi, MAKEINTRESOURCEW(1), IMAGE_ICON, sm, sm, 0);
    icoNormal = (HICON)LoadImageW(hi, MAKEINTRESOURCEW(2), IMAGE_ICON, sm, sm, 0);
    nid.hIcon = icoNormal;
    Shell_NotifyIconW(NIM_ADD, &nid);
    ChangeWindowMessageFilterEx(hwnd, WM_COPYDATA, MSGFLT_ALLOW, 0);   // the app isn't elevated; let it talk to us
    hQuiet = CreateEventW(0, TRUE, FALSE, L"Local\\ZenithGamingMode");
    loadSettings(); loadGames(); registerKeys();
    WCHAR own[MAX_PATH]; wsprintfW(own, L"%sZenithOverdrive.exe", dir);
    if (atLogon && S.notify && GetFileAttributesW(own) != INVALID_FILE_ATTRIBUTES && !sameFile(own, exe)) {
        nid.uFlags |= NIF_INFO; nid.dwInfoFlags = NIIF_INFO;
        lstrcpyW(nid.szInfoTitle, L"ZenithOverdrive was updated");
        lstrcpyW(nid.szInfo, L"Open ZenithOverdrive once, from Zenith Hub or its folder, to switch to the new version.");
        Shell_NotifyIconW(NIM_MODIFY, &nid); nid.uFlags &= ~NIF_INFO;
    }
    SetTimer(hwnd, TIMER_AUTO, AUTO_MS, 0);
    if (wcsstr(GetCommandLineW(), L"--open")) openUI();

    HKEY k; DWORD v = 0, sz = 4;
    if (!RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\ZenithOverdrive", 0, KEY_READ, &k)) {
        RegQueryValueExW(k, L"Gaming", 0, 0, (BYTE*)&v, &sz); RegCloseKey(k);
    }
    setMode(v != 0);

    MSG m;
    while (GetMessageW(&m, 0, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    return 0;
}
