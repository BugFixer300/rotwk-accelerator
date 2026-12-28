// d3d9.dll - picks the Direct3D 9 that suits this PC's graphics card (build 166).
//
// The game (and D3DX, which it uses) loads d3d9.dll from the game folder. This small DLL is that d3d9.dll. On the
// first Direct3D 9 call it chooses the real one and from then on passes every call on to it, unchanged:
//
//   (all in the "accelerator" folder - in the -mod folder since build 170, else beside this DLL; older places are still looked in)
//   1. dxvk\d3d9_dxvk3.dll   DXVK 3.2.1 - needs a Vulkan 1.3 driver AND the newer features DXVK 3 checks for
//   2. dxvk\d3d9_dxvk2.dll   DXVK 2.6.2 - needs a Vulkan 1.3 driver
//   3. dxvk\d3d9_dxvk1.dll   DXVK 1.10.3 - needs a Vulkan 1.1 driver (older cards)
//   4. Windows' own d3d9.dll (System32) - any card; the accelerator's render thread stays off there
//
// How it decides: it asks the Vulkan driver (vulkan-1.dll) which graphics cards there are and which Vulkan version
// each one supports, and writes that to bfme2_accel.log. DXVK 3 is only tried when a card reports Vulkan 1.3. Each
// DXVK that is tried must then really find a card it can use (Direct3DCreate9 and at least one adapter) - DXVK 3 can
// still refuse a Vulkan 1.3 card that lacks a feature it needs, and then the next one is taken. A file that is not
// there is skipped. Nothing is cached: the check runs at every start and takes a few hundredths of a second.
//
// [Engine] DxvkVersion in bfme2_accel.ini: Auto (default) | 3 | 2 | 1 | Native - a number starts the list there
// (a version that does not work still falls through to the next).
//
// The accelerator (tapi32.dll) asks BFME2_D3D9Backend() which DLL is really drawing, so its render thread hooks DXVK's
// own objects and recognises DXVK as before.
//
// Build 167 - safe while Windows is still loading the game: an overlay that is loaded with the game (the players'
// dinput8.dll hooks Direct3D) may call into d3d9.dll from its own start-up code before Windows has run this DLL's
// DllMain. Build 166 kept its lock and the C runtime's start-up in DllMain, and the game stopped with 0xC0000005
// before its first frame - most likely that. Now nothing depends on DllMain: the lock is a plain interlocked flag, the folder is found
// on first use, the C runtime is never started (the entry point is SelEntry; text is formatted by Windows'
// wsprintf; the C runtime library is still linked for the __try handler, memcpy and memset, which need no start-up),
// and the exports carry the same ordinals as DXVK's / Windows' d3d9.dll and begin with the usual
// "mov edi,edi / push ebp / mov ebp,esp" so a hooking overlay can patch them as it patches the real d3d9.dll.

#ifndef SEL_TEST
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

static volatile LONG g_lock = 0, g_done = 0;
static volatile DWORD g_lockOwner = 0;
static HMODULE g_backend = NULL;
static char g_dir[MAX_PATH] = "";      // the game folder (where this d3d9.dll is)
#include "aotr_accdir.h"
static void selLog(const char* fmt, ...);
static char g_accNote[600] = "";                 // build 206: a folder merged at start, said in the log once it can be written
static char g_acc[MAX_PATH] = "";      // build 170: <mod folder (or game folder)>\\accelerator - DXVK, dxvk.conf, ini, logs, caches
static char g_choice[160] = "not chosen yet";
static bool g_logOn = false;                           // only inside game.dat (a launcher in the folder writes nothing)
extern "C" void* __stdcall selResolve(int i);

// the argument after -mod on the command line (quoted or not), as aotr_filewarm.inc's fwModArg - no C runtime here
static bool selModArg(const wchar_t* cl, wchar_t* out, int cap) {
    if (!cl) return false;
    for (const wchar_t* p = cl; *p; ++p) {
        if ((p[0] == L'-' || p[0] == L'/') && (p[1] == L'm' || p[1] == L'M') && (p[2] == L'o' || p[2] == L'O') && (p[3] == L'd' || p[3] == L'D') &&
            (p[4] == L' ' || p[4] == L'\t') && (p == cl || p[-1] == L' ' || p[-1] == L'\t' || p[-1] == L'"')) {
            p += 5; while (*p == L' ' || *p == L'\t') ++p;
            int n = 0;
            if (*p == L'"') { ++p; while (*p && *p != L'"' && n < cap - 1) out[n++] = *p++; }
            else { while (*p && *p != L' ' && *p != L'\t' && n < cap - 1) out[n++] = *p++; }
            out[n] = 0;
            return n > 0;
        }
    }
    return false;
}

// the folder this DLL is in, and whether the program is game.dat - found on first use, not in DllMain
static void selPrepare() {
    HMODULE self = NULL;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&selResolve, &self)) self = NULL;
    char p[MAX_PATH]; DWORD n = self ? GetModuleFileNameA(self, p, MAX_PATH) : 0;
    if (n && n < MAX_PATH) { while (n && p[n - 1] != '\\' && p[n - 1] != '/') --n; p[n ? n - 1 : 0] = 0; lstrcpynA(g_dir, p, MAX_PATH); }
    else lstrcpynA(g_dir, ".", MAX_PATH);
    lstrcpynA(g_acc, g_dir, MAX_PATH);
    // build 170: the accelerator folder is in the mod's folder (-mod on the command line) when there is one, else
    // beside this DLL - the same rule as the accelerator's (aotr_accel.cpp aotrSetDir); an earlier build's folder
    // beside the DLL is moved there once (whichever of the two DLLs starts first does it)
    // build 177: BESIDE the mod's folder (...\\AgeoftheRing\\accelerator, next to aotr), out of the mod launcher's way
    char base[MAX_PATH]; lstrcpynA(base, g_dir, MAX_PATH);
    char modDir[MAX_PATH] = "";
    {
        wchar_t m[MAX_PATH], full[MAX_PATH];
        if (selModArg(GetCommandLineW(), m, MAX_PATH) && GetFullPathNameW(m, MAX_PATH, full, NULL)) {
            DWORD at = GetFileAttributesW(full);
            if (at != INVALID_FILE_ATTRIBUTES && !(at & FILE_ATTRIBUTE_DIRECTORY)) {      // -mod names a .big: its folder
                int L = lstrlenW(full); while (L && full[L - 1] != L'\\') --L; if (L) full[L - 1] = 0;
                at = GetFileAttributesW(full);
            }
            char a[MAX_PATH];
            if (at != INVALID_FILE_ATTRIBUTES && (at & FILE_ATTRIBUTE_DIRECTORY) &&
                WideCharToMultiByte(CP_ACP, 0, full, -1, a, MAX_PATH, NULL, NULL) > 0 && lstrlenA(a) < MAX_PATH - 24) {
                int L = lstrlenA(a); while (L && (a[L - 1] == '\\' || a[L - 1] == '/')) a[--L] = 0;
                if (L) {
                    lstrcpynA(modDir, a, MAX_PATH);
                    while (L && a[L - 1] != '\\' && a[L - 1] != '/') --L;           // its parent
                    while (L && (a[L - 1] == '\\' || a[L - 1] == '/')) --L;
                    if (L && a[L - 1] != ':') { a[L] = 0; lstrcpynA(base, a, MAX_PATH); } else lstrcpynA(base, modDir, MAX_PATH);   // a drive's root: inside the mod folder
                }
            }
        }
    }
    if (lstrlenA(base) < MAX_PATH - 24 && lstrlenA(g_dir) < MAX_PATH - 24) {
        char sub[MAX_PATH], old0[MAX_PATH], old1[MAX_PATH], old2[MAX_PATH], old3[MAX_PATH];
        wsprintfA(sub, "%s\\accelerator", base);
        if (modDir[0] && lstrlenA(modDir) < MAX_PATH - 24) wsprintfA(old0, "%s\\accelerator", modDir); else lstrcpynA(old0, sub, MAX_PATH);   // builds 170-176
        wsprintfA(old1, "%s\\accelerator", g_dir);                         // build 169 (beside the DLL)
        wsprintfA(old2, "%s\\BFME2 Accelerator", g_dir);                   // build 168
        wsprintfA(old3, "%s\\BFME2 Accelerator", base);
        const char* olds[4] = { old0, old1, old2, old3 };
        for (int i = 0; i < 4; ++i) { char one[600]; one[0] = 0; if (accAdopt(olds[i], sub, one, sizeof(one)) && one[0] && !g_accNote[0]) lstrcpynA(g_accNote, one, sizeof(g_accNote)); }   // build 206: merged, see aotr_accdir.h
        CreateDirectoryA(sub, NULL);
        DWORD at = GetFileAttributesA(sub);
        if (at != INVALID_FILE_ATTRIBUTES && (at & FILE_ATTRIBUTE_DIRECTORY)) lstrcpynA(g_acc, sub, MAX_PATH);
    }
    char e[MAX_PATH]; DWORD k = GetModuleFileNameA(NULL, e, MAX_PATH);
    if (k && k < MAX_PATH) { const char* leaf = e + k; while (leaf > e && leaf[-1] != '\\') --leaf; g_logOn = !lstrcmpiA(leaf, "game.dat"); }
    if (g_accNote[0]) selLog("files: %s.", g_accNote);
}

// ---------------------------------------------------------------- the log (the accelerator's, appended to)
static void selLog(const char* fmt, ...) {
    if (!g_logOn) return;
    char line[1100]; SYSTEMTIME st; GetLocalTime(&st);   // wsprintf writes at most 1024 characters
    int n = wsprintfA(line, "%02d:%02d:%02d.%03d  dxvk: ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    va_list a; va_start(a, fmt);
    char msg[1100]; int m = wvsprintfA(msg, fmt, a);
    va_end(a);
    if (m < 0) m = 0;
    if (m > 1024 - n - 3) m = 1024 - n - 3;
    for (int i = 0; i < m; ++i) line[n + i] = msg[i];
    n += m; line[n++] = '\r'; line[n++] = '\n';
    char path[MAX_PATH + 32]; wsprintfA(path, "%s\\bfme2_accel.log", g_acc);
    HANDLE h = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) { DWORD w = 0; WriteFile(h, line, (DWORD)n, &w, NULL); CloseHandle(h); }
}

// ---------------------------------------------------------------- what the Vulkan driver says
// Only the few Vulkan types needed, declared here (no Vulkan SDK needed to build this).
typedef void* VkInstance; typedef void* VkPhysicalDevice; typedef int VkResult;
typedef void (__stdcall* PFN_vkVoid)(void);
typedef PFN_vkVoid (__stdcall* PFN_vkGetInstanceProcAddr)(VkInstance, const char*);
typedef VkResult (__stdcall* PFN_vkEnumerateInstanceVersion)(UINT*);
struct VkApplicationInfo { int sType; const void* pNext; const char* pApplicationName; UINT applicationVersion; const char* pEngineName; UINT engineVersion; UINT apiVersion; };
struct VkInstanceCreateInfo { int sType; const void* pNext; UINT flags; const VkApplicationInfo* pApplicationInfo; UINT enabledLayerCount; const char* const* ppEnabledLayerNames; UINT enabledExtensionCount; const char* const* ppEnabledExtensionNames; };
typedef VkResult (__stdcall* PFN_vkCreateInstance)(const VkInstanceCreateInfo*, const void*, VkInstance*);
typedef void (__stdcall* PFN_vkDestroyInstance)(VkInstance, const void*);
typedef VkResult (__stdcall* PFN_vkEnumeratePhysicalDevices)(VkInstance, UINT*, VkPhysicalDevice*);
typedef void (__stdcall* PFN_vkGetPhysicalDeviceProperties)(VkPhysicalDevice, void*);
#define VK_MAKE_API_VERSION(major, minor) (((UINT)(major) << 22) | ((UINT)(minor) << 12))

struct VkProbe { bool loader; UINT instanceVersion; int devices; UINT bestApi; UINT bestDrv; int bestRank; char best[300]; };

static void vkDriverText(UINT vendor, UINT v, char* out, int cap) {
    (void)cap;                                                                                          // out holds 32: enough
    if (vendor == 0x10DE) wsprintfA(out, "%u.%u", v >> 22, (v >> 14) & 0xFF);                           // NVIDIA
    else if (vendor == 0x8086) wsprintfA(out, "%u.%u", v >> 14, v & 0x3FFF);                            // Intel on Windows
    else wsprintfA(out, "%u.%u.%u", v >> 22, (v >> 12) & 0x3FF, v & 0xFFF);                             // AMD and the rest
}
static const char* vkVendor(UINT v) {
    return v == 0x10DE ? "NVIDIA" : v == 0x1002 ? "AMD" : v == 0x8086 ? "Intel" : v == 0x5143 ? "Qualcomm" : v == 0x10005 ? "Mesa" : "other";
}

static void vkProbe(VkProbe* r) {
    { BYTE* z = (BYTE*)r; for (int q = 0; q < (int)sizeof(*r); ++q) z[q] = 0; }
    HMODULE vk = LoadLibraryA("vulkan-1.dll");
    if (!vk) { selLog("Vulkan: no Vulkan driver on this PC (vulkan-1.dll not found)."); return; }
    r->loader = true;
    PFN_vkGetInstanceProcAddr gipa = (PFN_vkGetInstanceProcAddr)GetProcAddress(vk, "vkGetInstanceProcAddr");
    if (!gipa) { selLog("Vulkan: vulkan-1.dll has no vkGetInstanceProcAddr."); return; }
    PFN_vkEnumerateInstanceVersion eiv = (PFN_vkEnumerateInstanceVersion)gipa(NULL, "vkEnumerateInstanceVersion");
    r->instanceVersion = VK_MAKE_API_VERSION(1, 0);
    if (eiv) eiv(&r->instanceVersion);
    PFN_vkCreateInstance ci = (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance");
    if (!ci) { selLog("Vulkan: no vkCreateInstance."); return; }
    VkApplicationInfo app = { 0, NULL, "BFME2 Accelerator DXVK selection", 1, "none", 0,
                              r->instanceVersion >= VK_MAKE_API_VERSION(1, 3) ? VK_MAKE_API_VERSION(1, 3) : r->instanceVersion };
    VkInstanceCreateInfo info = { 1, NULL, 0, &app, 0, NULL, 0, NULL };
    VkInstance inst = NULL;
    VkResult res = ci(&info, NULL, &inst);
    if (res != 0 || !inst) { selLog("Vulkan: the driver refused to start (vkCreateInstance %d).", res); return; }
    PFN_vkDestroyInstance di = (PFN_vkDestroyInstance)gipa(inst, "vkDestroyInstance");
    PFN_vkEnumeratePhysicalDevices epd = (PFN_vkEnumeratePhysicalDevices)gipa(inst, "vkEnumeratePhysicalDevices");
    PFN_vkGetPhysicalDeviceProperties gpp = (PFN_vkGetPhysicalDeviceProperties)gipa(inst, "vkGetPhysicalDeviceProperties");
    if (epd && gpp) {
        VkPhysicalDevice devs[16]; UINT n = 16;
        if (epd(inst, &n, devs) >= 0) {                  // VK_INCOMPLETE (5) still fills the first 16
            r->devices = (int)n;
            for (UINT i = 0; i < n && i < 16; ++i) {
                static BYTE props[4096];                 // VkPhysicalDeviceProperties is ~824 bytes; room to spare
                for (int z = 0; z < (int)sizeof(props); ++z) props[z] = 0;
                gpp(devs[i], props);
                UINT api = *(UINT*)(props + 0), drv = *(UINT*)(props + 4), vendor = *(UINT*)(props + 8), type = *(UINT*)(props + 16);
                const char* name = (const char*)(props + 20);
                char dv[32]; vkDriverText(vendor, drv, dv, sizeof(dv));
                static const char* kType[] = { "other", "integrated", "dedicated", "virtual", "CPU (software)" };
                selLog("Vulkan: card %u - %.120s (%s, %s), Vulkan %u.%u.%u, driver %s.", i, name, vkVendor(vendor),
                       type < 5 ? kType[type] : "?", api >> 22, (api >> 12) & 0x3FF, api & 0xFFF, dv);
                if (type != 4) {
                    // build 195: prefer Vulkan 1.1+ hardware, and on hybrid laptops prefer dedicated (type 2) over integrated (type 1)
                    int rank = (api >= VK_MAKE_API_VERSION(1, 1) ? 10 : 0) + (type == 2 ? 3 : type == 1 ? 2 : 1);
                    if (rank > r->bestRank || (rank == r->bestRank && api > r->bestApi)) {
                        r->bestRank = rank; r->bestApi = api; r->bestDrv = drv; lstrcpynA(r->best, name, 121);
                    }
                }
            }
        }
    }
    if (di) di(inst, NULL);
    // the Vulkan loader stays loaded: DXVK loads it again in a moment anyway
}

// ---------------------------------------------------------------- the candidates
struct Cand { const char* key; const char* file; const char* name; };
static const Cand kCand[] = {
    { "3",      "dxvk\\d3d9_dxvk3.dll", "DXVK 3.2.1" },
    { "2",      "dxvk\\d3d9_dxvk2.dll", "DXVK 2.6.2" },
    { "1",      "dxvk\\d3d9_dxvk1.dll", "DXVK 1.10.3" },
    { "native", NULL,                   "Windows' own Direct3D 9" },
};
#define NCAND 4

typedef void* (__stdcall* PFN_Direct3DCreate9)(UINT);

// does this d3d9 find a card? (Direct3DCreate9 and IDirect3D9::GetAdapterCount, then the object is released)
static bool tryBackend(HMODULE h, const char* name) {
    PFN_Direct3DCreate9 c9 = (PFN_Direct3DCreate9)GetProcAddress(h, "Direct3DCreate9");
    if (!c9) { selLog("%s: no Direct3DCreate9 in it - skipped.", name); return false; }
    void* d3d = NULL; UINT adapters = 0; bool crashed = false; DWORD code = 0;
    __try {
        d3d = c9(32);                                    // D3D_SDK_VERSION
        if (d3d) {
            adapters = ((UINT(__stdcall*)(void*))(*(void***)d3d)[4])(d3d);     // IDirect3D9::GetAdapterCount
            ((ULONG(__stdcall*)(void*))(*(void***)d3d)[2])(d3d);               // IDirect3D9::Release
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { crashed = true; code = GetExceptionCode(); }
    if (crashed) { selLog("%s: crashed while starting (exception %08X) - skipped.", name, (unsigned)code); return false; }
    if (!d3d) { selLog("%s: Direct3DCreate9 returned nothing - skipped.", name); return false; }
    if (!adapters) { selLog("%s: found no graphics card it can use - skipped.", name); return false; }
    selLog("%s: works - %u adapter%s.", name, adapters, adapters == 1 ? "" : "s");
    return true;
}

// build 192: a DXVK can end the whole process while it starts (DXVK 3.2 on a Radeon RX 560 closed the game inside
// Direct3DCreate9, with no exception to catch), so the version can not be tested safely inside the game. It is tried
// in a helper process first: rundll32 (the 32-bit one) loads this d3d9.dll and calls DxvkProbe below, which does the
// same test as tryBackend and reports by its exit code. A helper that dies, hangs or reports nothing = that version
// does not work, and the game goes on to the next one in the same start. A version that passed on this card (name and
// Vulkan version) is not tested again at later starts (dxvk_trial.ini, [Works]); the build-191 note stays as a backstop.
#define PROBE_OK 0x0B0E
extern "C" void CALLBACK DxvkProbe(HWND, HINSTANCE, LPSTR cmd, int) {
    UINT code = 1;
    InterlockedExchange(&g_done, 1);     // this process only tests: a d3d9 call from anything in it gets the plain fallbacks
    if (cmd) {
        while (*cmd == ' ' || *cmd == '"') ++cmd;
        char p[MAX_PATH + 64]; lstrcpynA(p, cmd, sizeof(p));
        for (int n = lstrlenA(p); n > 0 && (p[n - 1] == ' ' || p[n - 1] == '"'); --n) p[n - 1] = 0;
        HMODULE h = LoadLibraryA(p);
        if (!h) code = 2;
        else {
            PFN_Direct3DCreate9 c9 = (PFN_Direct3DCreate9)GetProcAddress(h, "Direct3DCreate9");
            code = 3;
            if (c9) {
                __try {
                    void* d3d = c9(32);
                    if (d3d) {
                        UINT a = ((UINT(__stdcall*)(void*))(*(void***)d3d)[4])(d3d);
                        ((ULONG(__stdcall*)(void*))(*(void***)d3d)[2])(d3d);
                        code = a ? PROBE_OK : 4;
                    }
                } __except (EXCEPTION_EXECUTE_HANDLER) { code = 5; }
            }
        }
    }
    TerminateProcess(GetCurrentProcess(), code);     // no clean-up of the DXVK: only the exit code matters
}
#pragma comment(linker, "/EXPORT:DxvkProbe=_DxvkProbe@16")

// true = the helper process started this DXVK and found a card; *why says what happened otherwise
static bool probeInHelper(const char* dll, char* why, int cap) {
    char self[MAX_PATH]; HMODULE me = NULL;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&probeInHelper, &me)
        || !GetModuleFileNameA(me, self, MAX_PATH)) { lstrcpynA(why, "this d3d9.dll's own path not found - test skipped", cap); return true; }
    char rd[MAX_PATH + 32]; UINT n = GetSystemWow64DirectoryA(rd, MAX_PATH);      // 64-bit Windows: SysWOW64
    if (!n || n >= MAX_PATH) n = GetSystemDirectoryA(rd, MAX_PATH);                // 32-bit Windows: System32
    if (!n || n >= MAX_PATH) { lstrcpynA(why, "rundll32 not found - test skipped", cap); return true; }
    lstrcatA(rd, "\\rundll32.exe");
    char cmd[3 * MAX_PATH + 128]; wsprintfA(cmd, "\"%s\" \"%s\",DxvkProbe %s", rd, self, dll);
    STARTUPINFOA si; PROCESS_INFORMATION pi; ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    if (!CreateProcessA(rd, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, g_dir, &si, &pi)) {
        wsprintfA(why, "the test process could not start (error %lu) - test skipped", GetLastError()); return true;
    }
    DWORD t0 = GetTickCount(), w = WaitForSingleObject(pi.hProcess, 20000), code = 0;
    if (w != WAIT_OBJECT_0) { TerminateProcess(pi.hProcess, 9); wsprintfA(why, "the test hung for 20 s"); }
    else GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    if (w != WAIT_OBJECT_0) return false;
    if (code == PROBE_OK) { wsprintfA(why, "%lu ms", GetTickCount() - t0); return true; }
    const char* r = code == 2 ? "could not be loaded" : code == 3 ? "Direct3DCreate9 gave nothing" : code == 4 ? "found no card it can use"
                  : code == 5 ? "crashed" : "the process was ended while it started";
    wsprintfA(why, "%s (exit code %lX)", r, code);
    return false;
}

// build 168: DXVK keeps its settings, log and cache in the accelerator folder too - set for this process only,
// and only where the player has not set the variable already. A dxvk.conf still in the game folder (an earlier build)
// is read by DXVK from there as before when the folder has none.
static void selDxvkPaths() {
    if (!lstrcmpiA(g_acc, g_dir)) return;
    char v[8], conf[MAX_PATH + 32];
    wsprintfA(conf, "%s\\dxvk.conf", g_acc);
    if (GetFileAttributesA(conf) != INVALID_FILE_ATTRIBUTES && !GetEnvironmentVariableA("DXVK_CONFIG_FILE", v, sizeof(v)))
        SetEnvironmentVariableA("DXVK_CONFIG_FILE", conf);
    static const char* const kDirs[] = { "DXVK_LOG_PATH", "DXVK_STATE_CACHE_PATH", "DXVK_SHADER_CACHE_PATH" };
    for (int i = 0; i < 3; ++i) if (!GetEnvironmentVariableA(kDirs[i], v, sizeof(v))) SetEnvironmentVariableA(kDirs[i], g_acc);
}

// build 205: DXVK's disk caches - the shader cache of DXVK 3.x (<exe>.dxvk.bin / .lut) and the pipeline state cache
// of 2.x / 1.x (<exe>.dxvk-cache) - only work where DXVK can write. A game folder under Program Files without
// administrator rights is not such a place, and DXVK then silently caches nothing: every start compiles everything
// again. So the folder is tried once; when it cannot be written, the caches go to %LOCALAPPDATA%\BFME2 Accelerator
// instead (only the variables this DLL set itself). The log says which cache files are there from earlier sessions.
static void selCaches() {
    char dir[MAX_PATH]; DWORD n = GetEnvironmentVariableA("DXVK_SHADER_CACHE_PATH", dir, sizeof(dir));
    if (!n || n >= sizeof(dir)) lstrcpynA(dir, g_acc, MAX_PATH);
    if (lstrlenA(dir) > MAX_PATH - 40) return;
    char probe[MAX_PATH + 40]; wsprintfA(probe, "%s\\~dxvk_write_test.tmp", dir);
    HANDLE h = CreateFileA(probe, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    DWORD le = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    else if (!lstrcmpiA(dir, g_acc)) {
        char la[MAX_PATH], alt[MAX_PATH + 32];
        DWORD m = GetEnvironmentVariableA("LOCALAPPDATA", la, sizeof(la));
        if (m && m < MAX_PATH - 32) {
            wsprintfA(alt, "%s\\BFME2 Accelerator", la);
            CreateDirectoryA(alt, NULL);
            DWORD at = GetFileAttributesA(alt);
            if (at != INVALID_FILE_ATTRIBUTES && (at & FILE_ATTRIBUTE_DIRECTORY)) {
                SetEnvironmentVariableA("DXVK_SHADER_CACHE_PATH", alt);
                char sv[MAX_PATH]; DWORD k = GetEnvironmentVariableA("DXVK_STATE_CACHE_PATH", sv, sizeof(sv));
                if (k && k < sizeof(sv) && !lstrcmpiA(sv, g_acc)) SetEnvironmentVariableA("DXVK_STATE_CACHE_PATH", alt);
                selLog("shader cache: %s cannot be written to (error %lu) - DXVK keeps its shader and pipeline caches in %s instead.", dir, le, alt);
                lstrcpynA(dir, alt, MAX_PATH);
            }
        }
    }
    char pat[MAX_PATH + 16], list[400]; list[0] = 0; int files = 0; DWORD kb = 0;
    wsprintfA(pat, "%s\\*.dxvk*", dir);
    WIN32_FIND_DATAA fd; HANDLE f = FindFirstFileA(pat, &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            DWORD k = fd.nFileSizeHigh ? 0xFFFFFFFFu / 1024 : fd.nFileSizeLow / 1024; kb += k; ++files;
            char one[MAX_PATH + 32]; wsprintfA(one, "%s%s (%lu KB)", list[0] ? ", " : "", fd.cFileName, k);
            if (lstrlenA(list) + lstrlenA(one) < (int)sizeof(list) - 8) lstrcatA(list, one);
        } while (FindNextFileA(f, &fd));
        FindClose(f);
    }
    if (files) selLog("shader cache: from earlier sessions in %s: %s - shaders and pipelines met before are read back instead of compiled again; DXVK makes anything new or changed again by itself.", dir, list);
    else selLog("shader cache: none yet in %s - DXVK fills it as the game's shaders are met (the first start and the first look at each army or effect), and reads it back from the next start on.", dir);
}

static void selectBackend() {
    char ini[MAX_PATH + 32]; wsprintfA(ini, "%s\\bfme2_accel.ini", g_acc);
    if (GetFileAttributesA(ini) == INVALID_FILE_ATTRIBUTES) wsprintfA(ini, "%s\\accelerator\\bfme2_accel.ini", g_dir);   // not moved yet
    if (GetFileAttributesA(ini) == INVALID_FILE_ATTRIBUTES) wsprintfA(ini, "%s\\bfme2_accel.ini", g_dir);
    selDxvkPaths();
    selCaches();
    char want[32]; GetPrivateProfileStringA("Engine", "DxvkVersion", "Auto", want, sizeof(want), ini);
    for (char* c = want; *c; ++c) { if (*c >= 'A' && *c <= 'Z') *c += 32; if (*c == ' ' || *c == ';') { *c = 0; break; } }

    VkProbe vp; bool probed = false;
    __try { vkProbe(&vp); probed = true; } __except (EXCEPTION_EXECUTE_HANDLER) { selLog("Vulkan: the check crashed (exception %08X) - every DXVK is still tried.", (unsigned)GetExceptionCode()); }
    bool vk13 = probed && vp.bestApi >= VK_MAKE_API_VERSION(1, 3);
    if (probed) {
        if (!vp.loader) {}
        else if (!vp.devices) selLog("Vulkan: no graphics card reported.");
        else selLog("Vulkan: best card %s supports Vulkan %u.%u - %s.", vp.best, vp.bestApi >> 22, (vp.bestApi >> 12) & 0x3FF,
                    vk13 ? "Vulkan 1.3: DXVK 3.2.1 is tried first" : vp.bestApi >= VK_MAKE_API_VERSION(1, 1) ? "below Vulkan 1.3: DXVK 3.2.1 and 2.6.2 cannot run; DXVK 1.10.3 can"
                                                                                                         : "below Vulkan 1.1: no DXVK can run");
    }

    // build 191: a DXVK that ends the whole process while it starts (DXVK 3.2 on a Radeon RX 560: Vulkan 1.3, but the
    // game closed inside Direct3DCreate9 with no exception to catch) cannot be skipped in the same start. So a note
    // is written before each try and removed after it; a note still there at the next start names the version that
    // took the game down, and that version is skipped on this card from then on (Auto only - a DxvkVersion set by
    // hand is always tried). Deleting dxvk_trial.ini tries every version again (for example after a driver update).
    char trial[MAX_PATH + 32]; wsprintfA(trial, "%s\\dxvk_trial.ini", g_acc);
    char card[160]; wsprintfA(card, "%.108s|%u|%u", probed && vp.devices ? vp.best : "?", probed ? (unsigned)vp.bestApi : 0u, probed ? (unsigned)vp.bestDrv : 0u);
    {
        char was[16]; GetPrivateProfileStringA("Trying", "Now", "", was, sizeof(was), trial);
        if (was[0]) {
            for (int k = 0; k < NCAND; ++k) if (!lstrcmpA(was, kCand[k].key)) {
                char wcard[160]; GetPrivateProfileStringA("Trying", "Card", "", wcard, sizeof(wcard), trial);
                WritePrivateProfileStringA("Failed", kCand[k].key, wcard, trial);
                selLog("%s closed the game while it was starting last time (on %s) - it is skipped on this card from now on. "
                       "Delete %s to try it again.", kCand[k].name, wcard, trial);
            }
            WritePrivateProfileStringA("Trying", NULL, NULL, trial);
        }
    }
    const bool autoPick = !lstrcmpA(want, "auto");

    int start = 0;
    if (!lstrcmpA(want, "3")) start = 0; else if (!lstrcmpA(want, "2")) start = 1; else if (!lstrcmpA(want, "1")) start = 2;
    else if (!lstrcmpA(want, "native")) start = 3;
    if (lstrcmpA(want, "auto")) selLog("[Engine] DxvkVersion = %s - starting the list at %s.", want, kCand[start].name);

    for (int i = start; i < NCAND && !g_backend; ++i) {
        const Cand& c = kCand[i];
        char path[MAX_PATH + 64];
        if (c.file) {
            if (autoPick && probed) {
                if (!vp.loader || vp.bestApi < VK_MAKE_API_VERSION(1, 1)) { selLog("%s: skipped - no Vulkan 1.1+ driver found.", c.name); continue; }
                if ((i == 0 || i == 1) && !vk13) { selLog("%s: skipped - it needs Vulkan 1.3.", c.name); continue; }
            }
            wsprintfA(path, "%s\\%s", g_acc, c.file);
            if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) wsprintfA(path, "%s\\accelerator\\%s", g_dir, c.file);   // build 169's place
            if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) wsprintfA(path, "%s\\%s", g_dir, c.file);      // build 166-167's place
            if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) { selLog("%s: %s is not there - skipped.", c.name, c.file); continue; }
        } else {
            UINT n = GetSystemDirectoryA(path, MAX_PATH - 16);
            if (!n || n >= MAX_PATH - 16) continue;
            lstrcatA(path, "\\d3d9.dll");
        }
        if (autoPick && c.file) {
            char f[160]; GetPrivateProfileStringA("Failed", c.key, "", f, sizeof(f), trial);
            if (f[0] && !lstrcmpA(f, card)) { selLog("%s: skipped - it closed the game while starting on this card before (%s).", c.name, trial); continue; }
        }
        if (c.file) {
            char wk[160]; GetPrivateProfileStringA("Works", c.key, "", wk, sizeof(wk), trial);
            if (lstrcmpA(wk, card)) {
                char why[160] = "";
                bool good = probeInHelper(path, why, sizeof(why));
                if (!good) {
                    selLog("%s: does not work on this card - tested in a separate process first: %s. Going on to the next version.", c.name, why);
                    WritePrivateProfileStringA("Failed", c.key, card, trial);
                    continue;
                }
                selLog("%s: tested in a separate process first - it starts (%s).", c.name, why);
            }
        }
        if (c.file) { WritePrivateProfileStringA("Trying", "Now", c.key, trial); WritePrivateProfileStringA("Trying", "Card", card, trial); }
        HMODULE h = LoadLibraryA(path);
        if (!h) { DWORD le = GetLastError(); if (c.file) WritePrivateProfileStringA("Trying", NULL, NULL, trial); selLog("%s: could not be loaded (error %lu) - skipped.", c.name, le); continue; }
        bool ok = tryBackend(h, c.name);
        if (c.file) WritePrivateProfileStringA("Trying", NULL, NULL, trial);     // it came back: no note left behind
        if (ok && c.file) WritePrivateProfileStringA("Works", c.key, card, trial);
        if (!ok && c.file) WritePrivateProfileStringA("Works", c.key, NULL, trial);
        if (ok) {
            g_backend = h;
            char t[MAX_PATH + 96]; wsprintfA(t, "%s (%s)", c.name, path); lstrcpynA(g_choice, t, sizeof(g_choice));
        }
        // a DXVK that did not work stays loaded but unused: unloading it while its threads may still be ending is
        // not worth the risk for a few MB of address space
    }
    if (g_backend) selLog("Direct3D 9 for this session: %s.", g_choice);
    else selLog("no Direct3D 9 worked - the game cannot start its graphics. Check the graphics driver.");
}

// true once a Direct3D 9 has been chosen (or none could be); false when this thread is already inside the choice
// (a DXVK or driver calling back into d3d9.dll while it starts) - the caller then gets a harmless "not available"
static bool ensureSelected() {
    if (g_done) return true;
    DWORD me = GetCurrentThreadId();
    if (g_lockOwner == me) return false;
    while (InterlockedCompareExchange(&g_lock, 1, 0)) Sleep(1);
    g_lockOwner = me;
    if (!g_done) {
        selPrepare();
        __try { selectBackend(); } __except (EXCEPTION_EXECUTE_HANDLER) { selLog("selection failed (exception %08X).", (unsigned)GetExceptionCode()); }
        InterlockedExchange(&g_done, 1);
    }
    g_lockOwner = 0;
    InterlockedExchange(&g_lock, 0);
    return true;
}

// ---------------------------------------------------------------- the 17 exports, passed on
static int __stdcall fb0(void) { return 0; }
static int __stdcall fb4(DWORD) { return 0; }
static int __stdcall fb8(DWORD, DWORD) { return 0; }
static int __stdcall fb12(DWORD, DWORD, DWORD) { return 0; }
static int __stdcall fb16(DWORD, DWORD, DWORD, DWORD) { return 0; }
static int __stdcall fb20(DWORD, DWORD, DWORD, DWORD, DWORD) { return 0; }
static HRESULT __stdcall fbCreate9Ex(DWORD, void** out) { if (out) *out = NULL; return E_FAIL; }

struct Exp { const char* name; void* fallback; };
static const Exp kExp[] = {
    { "D3DPERF_BeginEvent",                        (void*)&fb8  },
    { "D3DPERF_EndEvent",                          (void*)&fb0  },
    { "D3DPERF_GetStatus",                         (void*)&fb0  },
    { "D3DPERF_QueryRepeatFrame",                  (void*)&fb0  },
    { "D3DPERF_SetMarker",                         (void*)&fb8  },
    { "D3DPERF_SetOptions",                        (void*)&fb4  },
    { "D3DPERF_SetRegion",                         (void*)&fb8  },
    { "DebugSetLevel",                             (void*)&fb0  },
    { "DebugSetMute",                              (void*)&fb0  },
    { "Direct3D9EnableMaximizedWindowedModeShim",  (void*)&fb4  },
    { "Direct3DCreate9",                           (void*)&fb4  },      // NULL: no Direct3D
    { "Direct3DCreate9Ex",                         (void*)&fbCreate9Ex },
    { "Direct3DCreate9On12",                       (void*)&fb12 },
    { "Direct3DCreate9On12Ex",                     (void*)&fb16 },
    { "Direct3DShaderValidatorCreate9",            (void*)&fb0  },
    { "PSGPError",                                 (void*)&fb12 },
    { "PSGPSampleTexture",                         (void*)&fb20 },
};
#define NEXP 17
static void* volatile g_target[NEXP];

extern "C" void* __stdcall selResolve(int i) {
    void* t = g_target[i];
    if (t) return t;
    if (!ensureSelected()) return kExp[i].fallback;
    FARPROC f = g_backend ? GetProcAddress(g_backend, kExp[i].name) : NULL;
    t = f ? (void*)f : kExp[i].fallback;
    g_target[i] = t;
    return t;
}

#ifndef SEL_TEST
// each export: the usual hookable start (mov edi,edi / push ebp / mov ebp,esp - 5 bytes an overlay may overwrite),
// then find the real function (choosing the Direct3D 9 on the very first call) and jump to it with the caller's
// arguments untouched on the stack. Ordinals as in DXVK's and Windows' d3d9.dll.
#define TH(i, NAME, ORD) \
    extern "C" __declspec(naked) void th_##i() { \
        __asm mov edi, edi __asm push ebp __asm mov ebp, esp __asm pop ebp \
        __asm push i __asm call selResolve __asm jmp eax } \
    __pragma(comment(linker, "/EXPORT:" NAME "=_th_" #i ",@" #ORD))
TH(0,  "D3DPERF_BeginEvent", 27)
TH(1,  "D3DPERF_EndEvent", 28)
TH(2,  "D3DPERF_GetStatus", 29)
TH(3,  "D3DPERF_QueryRepeatFrame", 30)
TH(4,  "D3DPERF_SetMarker", 31)
TH(5,  "D3DPERF_SetOptions", 32)
TH(6,  "D3DPERF_SetRegion", 33)
TH(7,  "DebugSetLevel", 34)
TH(8,  "DebugSetMute", 35)
TH(9,  "Direct3D9EnableMaximizedWindowedModeShim", 36)
TH(10, "Direct3DCreate9", 37)
TH(11, "Direct3DCreate9Ex", 38)
TH(12, "Direct3DCreate9On12", 20)
TH(13, "Direct3DCreate9On12Ex", 21)
TH(14, "Direct3DShaderValidatorCreate9", 24)
TH(15, "PSGPError", 25)
TH(16, "PSGPSampleTexture", 26)

// for the accelerator: which DLL is really drawing (NULL before the first Direct3D call), and in words
extern "C" __declspec(dllexport) HMODULE __cdecl BFME2_D3D9Backend(void) { return g_backend; }
extern "C" __declspec(dllexport) const char* __cdecl BFME2_D3D9Choice(void) { return g_choice; }

// The entry point (/ENTRY:SelEntry - the C runtime is never started). Nothing here: everything happens on first use,
// so a call that arrives before Windows runs this (an overlay's start-up code) works just the same.
extern "C" BOOL WINAPI SelEntry(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(h);
    return TRUE;
}
#endif  // SEL_TEST
