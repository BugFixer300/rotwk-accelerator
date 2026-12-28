// WorldBuilder script execution logger & diagnostic profiler (read only, zero gameplay/MP-sync impact).
// Hooks ScriptEngine::executeActionList at 0x0060C1C9 (RotWK 2.02 / AOTR game.dat):
//   void __thiscall ScriptEngine::executeActionList(ScriptAction* actionList, Script* script, void* rtData)
// Logs every fired WorldBuilder script (player, script name, THEN/ELSE/SUB branch, 1-shot/sub flags,
// action opcodes, logic frame, execution time in us) to accelerator\bfme2_accel_scripts.log, plus a
// per-player & top-script summary every 30 s and at process exit.
//
// [Engine] in bfme2_accel.ini:
//   ScriptLog = 1             (default 1 in build_diag.bat, 0 in build_release.bat; 0 = off)
//   ScriptLogMaxPerScript = 20 (detailed lines per unique player+script+branch before suppressing repeats; 0 = unlimited)
//   ScriptLogSlowUs = 500     (always log any single script execution >= N us even after repeat cap; 0 = off)
//   ScriptLogMaxMB = 50       (stop writing detailed lines once log reaches N MB; summaries still written)
//   ScriptLogFilter =         (optional case-insensitive substring filter on player or script name)

#define SD_EXEC_VA      0x0060C1C9
#define SD_MAX_ENTRIES  4096
#define SD_HASH_SIZE    8192
#define SD_MAX_PLAYERS  64
#define SD_BUF_CAP      65536

typedef void (__fastcall *tSdExecActionList)(void* self, void* edx, void* actionList, void* script, void* rtData);

struct SdEntry {
    DWORD used;
    DWORD hash;
    char  player[48];
    char  script[112];
    char  branch[8];
    BYTE  oneShot;
    BYTE  subroutine;
    WORD  actionCount;
    DWORD count;
    DWORD logged;
    LONGLONG totalUs;
    DWORD maxUs;
    DWORD firstFrame;
    DWORD lastFrame;
};

struct SdPlayerStat {
    DWORD used;
    char  player[48];
    DWORD fires;
    DWORD uniqueScripts;
    LONGLONG totalUs;
};

static tSdExecActionList o_sdExecActionList = NULL;
static int   g_sdOn            = 0;
static int   g_sdMaxPerScript  = 20;
static int   g_sdSlowUs        = 500;
static int   g_sdMaxMB         = 50;
static char  g_sdFilter[64]    = { 0 };
static char  g_sdFile[MAX_PATH]= { 0 };
static HANDLE g_sdHandle       = INVALID_HANDLE_VALUE;
static CRITICAL_SECTION g_sdCs;
static int   g_sdCsInit        = 0;
static SdEntry*      g_sdEnt   = NULL;
static WORD*         g_sdHash  = NULL;
static SdPlayerStat  g_sdPl[SD_MAX_PLAYERS];
static int           g_sdPlN   = 0;
static int           g_sdEntN  = 0;
static DWORD         g_sdTotalFires = 0;
static LONGLONG      g_sdTotalUs    = 0;
static DWORD         g_sdBytesWritten = 0;
static DWORD         g_sdLastFlushTick = 0;
static DWORD         g_sdLastSummaryTick = 0;
static int           g_sdCappedNoted = 0;
static LARGE_INTEGER g_sdFreq;
static char*         g_sdBuf   = NULL;
static DWORD         g_sdBufLen = 0;

static void sdFlushBufLocked() {
    if (g_sdHandle == INVALID_HANDLE_VALUE || !g_sdBuf || g_sdBufLen == 0) return;
    DWORD wr = 0;
    WriteFile(g_sdHandle, g_sdBuf, g_sdBufLen, &wr, NULL);
    g_sdBytesWritten += wr;
    g_sdBufLen = 0;
}

static void sdWriteLocked(const char* s, DWORD len) {
    if (g_sdHandle == INVALID_HANDLE_VALUE || !g_sdBuf || !len) return;
    if (len >= SD_BUF_CAP) {
        sdFlushBufLocked();
        DWORD wr = 0;
        WriteFile(g_sdHandle, s, len, &wr, NULL);
        g_sdBytesWritten += wr;
        return;
    }
    if (g_sdBufLen + len > SD_BUF_CAP) sdFlushBufLocked();
    memcpy(g_sdBuf + g_sdBufLen, s, len);
    g_sdBufLen += len;
}

static void sdWriteLineLocked(const char* line) {
    DWORD len = (DWORD)lstrlenA(line);
    sdWriteLocked(line, len);
    sdWriteLocked("\r\n", 2);
}

static void sdPrintfLocked(const char* fmt, ...) {
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = wvsprintfA(tmp, fmt, ap);
    va_end(ap);
    if (n > 0) {
        sdWriteLocked(tmp, (DWORD)n);
        sdWriteLocked("\r\n", 2);
    }
}

static int sdContainsCI(const char* hay, const char* needle) {
    if (!needle || !needle[0]) return 1;
    if (!hay || !hay[0]) return 0;
    for (const char* p = hay; *p; p++) {
        const char* a = p;
        const char* b = needle;
        while (*a && *b) {
            char ca = (*a >= 'A' && *a <= 'Z') ? (*a + 32) : *a;
            char cb = (*b >= 'A' && *b <= 'Z') ? (*b + 32) : *b;
            if (ca != cb) break;
            a++; b++;
        }
        if (!*b) return 1;
    }
    return 0;
}

// Read SAGE StringBase<char> (Header* m_data; Header { int ref_count; WORD length; WORD cap; char data[1]; })
static void sdReadAsciiString(const void* strObj, char* out, int outCap) {
    out[0] = 0;
    if (!strObj || outCap < 2) return;
    __try {
        const BYTE* hdr = *(const BYTE* const*)strObj;
        if (!hdr || (ULONG_PTR)hdr < 0x10000) return;
        WORD len = *(const WORD*)(hdr + 4);
        if (len == 0) return;
        if (len > (WORD)(outCap - 1)) len = (WORD)(outCap - 1);
        const char* src = (const char*)(hdr + 8);
        int j = 0;
        for (WORD i = 0; i < len; i++) {
            unsigned char c = (unsigned char)src[i];
            if (c == 0) break;
            out[j++] = (c >= 32 && c < 127) ? (char)c : '?';
        }
        out[j] = 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out[0] = 0;
    }
}

static const char* sdOpName(int op) {
    switch (op) {
        case 1:   return "SET_FLAG";
        case 2:   return "SET_CTR";
        case 3:   return "VICTORY";
        case 4:   return "DEFEAT";
        case 5:   return "NO_OP";
        case 6:   return "SET_TIMER";
        case 7:   return "PLAY_SFX";
        case 8:   return "ENABLE_SCR";
        case 9:   return "DISABLE_SCR";
        case 10:  return "CALL_SUB";
        case 13:  return "MOVE_TEAM";
        case 15:  return "INC_CTR";
        case 16:  return "DEC_CTR";
        case 20:  return "SET_MSEC_TMR";
        case 23:  return "CREATE_OBJ";
        case 33:  return "TEAM_ATK_TEAM";
        case 34:  return "CREATE_REINF";
        case 38:  return "MOVE_UNIT";
        case 40:  return "CREATE_NAMED";
        case 41:  return "CREATE_UNN";
        case 46:  return "TEAM_ATTITUDE";
        case 58:  return "NAMED_GUARD";
        case 59:  return "TEAM_GUARD";
        case 61:  return "TEAM_HUNT";
        case 70:  return "BUILD_TEAM";
        case 72:  return "NAMED_DEL";
        case 73:  return "TEAM_DEL";
        case 75:  return "NAMED_KILL";
        case 76:  return "TEAM_KILL";
        case 77:  return "PLAYER_KILL";
        case 87:  return "XFER_NAMED";
        case 99:  return "PLAYER_HUNT";
        case 102: return "MUSIC_SET";
        case 142: return "CAPTION";
        case 156: return "XFER_TEAM";
        case 157: return "SET_MONEY";
        case 158: return "GIVE_MONEY";
        case 163: return "SHOW_TIMER";
        case 164: return "HIDE_TIMER";
        case 202: return "UNIT_ABIL";
        case 240: return "SHOW_CTR";
        case 241: return "HIDE_CTR";
        case 245: return "TEAM_ABIL";
        case 255: return "SKIRM_SPOW";
        case 267: return "TEAM_ABIL_EN";
        case 280: return "GRANT_SCI";
        case 281: return "BUY_SCI";
        case 291: return "OBJLIST_ADD";
        case 302: return "SCI_AVAIL";
        case 313: return "SPAWN_NAMED";
        case 381: return "BASE_UNPACK";
        case 386: return "BUILD_FOUND";
        case 387: return "ALLOW_BLDG";
        case 398: return "RECRUIT_FROM";
        case 403: return "TEAM_UPG";
        case 419: return "PLAYER_UPG";
        case 423: return "TEAM_HP";
        case 451: return "POP_MUSIC";
        case 482: return "AUTO_ABIL";
        case 493: return "UNPACK_FREE";
        case 503: return "TEAM_TP";
        case 504: return "OVERRIDE_CP";
        case 537: return "TEAM_STATUS";
        case 544: return "ATKMOVE_TEAM";
        case 571: return "FIRE_SPOW_WP";
        case 589: return "NOTIF_BOX";
        case 593: return "NOTIF_PORTRAIT";
        default:  return NULL;
    }
}

static void sdSummarizeActions(void* actionList, char* out, int outCap, WORD* outCount) {
    out[0] = 0;
    *outCount = 0;
    if (!actionList) return;
    int pos = 0;
    int shown = 0;
    __try {
        const BYTE* cur = (const BYTE*)actionList;
        for (int i = 0; i < 64 && cur && (ULONG_PTR)cur >= 0x10000; i++) {
            int op = *(const int*)(cur + 4);
            (*outCount)++;
            if (shown < 6 && pos + 24 < outCap) {
                if (shown > 0) { out[pos++] = ','; }
                const char* nm = sdOpName(op);
                if (nm) {
                    int n = lstrlenA(nm);
                    if (pos + n < outCap - 8) { memcpy(out + pos, nm, n); pos += n; }
                } else {
                    char nb[16];
                    int n = wsprintfA(nb, "#%d", op);
                    if (pos + n < outCap - 8) { memcpy(out + pos, nb, n); pos += n; }
                }
                shown++;
            }
            cur = *(const BYTE* const*)(cur + 0x3C);
        }
        if (*outCount > shown && pos + 8 < outCap) {
            pos += wsprintfA(out + pos, ",+%d", (int)(*outCount - shown));
        }
        out[pos] = 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out[pos] = 0;
    }
}

static DWORD sdHashKey(const char* pl, const char* sc, const char* br) {
    DWORD h = 2166136261u;
    for (const char* p = pl; *p; p++) h = (h ^ (BYTE)*p) * 16777619u;
    h = (h ^ '|') * 16777619u;
    for (const char* p = sc; *p; p++) h = (h ^ (BYTE)*p) * 16777619u;
    h = (h ^ '|') * 16777619u;
    for (const char* p = br; *p; p++) h = (h ^ (BYTE)*p) * 16777619u;
    return h ? h : 1;
}

static SdPlayerStat* sdFindPlayerLocked(const char* pl) {
    for (int i = 0; i < g_sdPlN; i++) {
        if (lstrcmpA(g_sdPl[i].player, pl) == 0) return &g_sdPl[i];
    }
    if (g_sdPlN >= SD_MAX_PLAYERS) return NULL;
    SdPlayerStat* ps = &g_sdPl[g_sdPlN++];
    ZeroMemory(ps, sizeof(*ps));
    ps->used = 1;
    lstrcpynA(ps->player, pl, sizeof(ps->player));
    return ps;
}

static SdEntry* sdFindOrAddLocked(const char* pl, const char* sc, const char* br, BYTE oneShot, BYTE sub, WORD actCnt, int* isNew) {
    *isNew = 0;
    if (!g_sdEnt || !g_sdHash) return NULL;
    DWORD h = sdHashKey(pl, sc, br);
    DWORD mask = SD_HASH_SIZE - 1;
    DWORD slot = h & mask;
    for (DWORD probe = 0; probe < SD_HASH_SIZE; probe++) {
        WORD idx = g_sdHash[slot];
        if (idx == 0) {
            if (g_sdEntN >= SD_MAX_ENTRIES) return NULL;
            SdEntry* e = &g_sdEnt[g_sdEntN];
            ZeroMemory(e, sizeof(*e));
            e->used = 1;
            e->hash = h;
            lstrcpynA(e->player, pl, sizeof(e->player));
            lstrcpynA(e->script, sc, sizeof(e->script));
            lstrcpynA(e->branch, br, sizeof(e->branch));
            e->oneShot = oneShot;
            e->subroutine = sub;
            e->actionCount = actCnt;
            g_sdEntN++;
            g_sdHash[slot] = (WORD)g_sdEntN; // 1-based
            *isNew = 1;
            return e;
        }
        SdEntry* e = &g_sdEnt[idx - 1];
        if (e->hash == h && lstrcmpA(e->script, sc) == 0 && lstrcmpA(e->player, pl) == 0 && lstrcmpA(e->branch, br) == 0) {
            return e;
        }
        slot = (slot + 1) & mask;
    }
    return NULL;
}

static void sdWriteSummaryLocked(const char* reason) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    sdPrintfLocked("");
    sdPrintfLocked("================ SCRIPT DIAGNOSTIC SUMMARY (%s) %02d:%02d:%02d ================",
                   reason, st.wHour, st.wMinute, st.wSecond);
    sdPrintfLocked("Total firings: %u | Unique (player+script+branch): %d | Total script time: %u ms",
                   g_sdTotalFires, g_sdEntN, (DWORD)(g_sdTotalUs / 1000));
    sdWriteLineLocked("-- Per-Player Script Activity --");
    for (int i = 0; i < g_sdPlN; i++) {
        sdPrintfLocked("  %-24s | fires=%7u | unique=%4u | total=%6u ms",
                       g_sdPl[i].player, g_sdPl[i].fires, g_sdPl[i].uniqueScripts,
                       (DWORD)(g_sdPl[i].totalUs / 1000));
    }
    // Top 40 by totalUs (simple selection pass, N <= 4096)
    sdWriteLineLocked("-- Top 40 Scripts by Total Time (us) --");
    BYTE picked[SD_MAX_ENTRIES];
    ZeroMemory(picked, sizeof(picked));
    int topN = g_sdEntN < 40 ? g_sdEntN : 40;
    for (int k = 0; k < topN; k++) {
        int best = -1;
        for (int i = 0; i < g_sdEntN; i++) {
            if (picked[i]) continue;
            if (best < 0 || g_sdEnt[i].totalUs > g_sdEnt[best].totalUs) best = i;
        }
        if (best < 0) break;
        picked[best] = 1;
        SdEntry* e = &g_sdEnt[best];
        sdPrintfLocked("  %2d. [%-16s] %-44s (%-4s) fires=%5u total=%7u us max=%6u us f=%u..%u",
                       k + 1, e->player, e->script, e->branch, e->count,
                       (DWORD)e->totalUs, e->maxUs, e->firstFrame, e->lastFrame);
    }
    sdWriteLineLocked("================================================================================");
    sdFlushBufLocked();
}

static void __fastcall hkSdExecActionList(void* self, void* edx, void* actionList, void* script, void* rtData) {
    if (!g_sdOn || !o_sdExecActionList) {
        if (o_sdExecActionList) o_sdExecActionList(self, edx, actionList, script, rtData);
        return;
    }

    char player[48];
    char sname[112];
    char actSum[160];
    const char* branch = "ACT";
    BYTE oneShot = 0, sub = 0;
    WORD actCnt = 0;
    DWORD frame = 0;

    player[0] = 0; sname[0] = 0; actSum[0] = 0;
    __try {
        DWORD gl = *(volatile DWORD*)(ULONG_PTR)0x00DE412C;
        if (gl) frame = *(volatile DWORD*)(ULONG_PTR)(gl + 0x40);
        if (self) sdReadAsciiString((const BYTE*)self + 0x1A20C, player, sizeof(player));
        if (!player[0]) lstrcpyA(player, "<Global>");
        if (rtData) sdReadAsciiString(rtData, sname, sizeof(sname));
        if (script) {
            if (!sname[0]) sdReadAsciiString((const BYTE*)script + 0x04, sname, sizeof(sname));
            oneShot = *((const BYTE*)script + 0x29);
            sub     = *((const BYTE*)script + 0x2A);
            void* thenAct = *(void* const*)((const BYTE*)script + 0x34);
            void* elseAct = *(void* const*)((const BYTE*)script + 0x38);
            if (actionList == thenAct)      branch = sub ? "SUB" : "THEN";
            else if (actionList == elseAct) branch = "ELSE";
        }
        if (!sname[0]) lstrcpyA(sname, "<Unnamed>");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (!player[0]) lstrcpyA(player, "<Err>");
        if (!sname[0])  lstrcpyA(sname, "<Err>");
    }

    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    o_sdExecActionList(self, edx, actionList, script, rtData);
    QueryPerformanceCounter(&t1);

    DWORD us = 0;
    if (g_sdFreq.QuadPart > 0) {
        LONGLONG dt = t1.QuadPart - t0.QuadPart;
        if (dt > 0) us = (DWORD)((dt * 1000000LL) / g_sdFreq.QuadPart);
    }

    if (g_sdFilter[0] && !sdContainsCI(sname, g_sdFilter) && !sdContainsCI(player, g_sdFilter)) {
        return;
    }

    EnterCriticalSection(&g_sdCs);
    g_sdTotalFires++;
    g_sdTotalUs += us;

    int isNew = 0;
    SdEntry* e = sdFindOrAddLocked(player, sname, branch, oneShot, sub, 0, &isNew);
    SdPlayerStat* ps = sdFindPlayerLocked(player);
    if (ps) {
        ps->fires++;
        ps->totalUs += us;
        if (isNew) ps->uniqueScripts++;
    }
    DWORD cnt = 1;
    int doLog = 1;
    if (e) {
        if (e->count == 0) e->firstFrame = frame;
        e->lastFrame = frame;
        e->count++;
        e->totalUs += us;
        if (us > e->maxUs) e->maxUs = us;
        cnt = e->count;
        if (g_sdMaxPerScript > 0 && (int)e->logged >= g_sdMaxPerScript) {
            doLog = (g_sdSlowUs > 0 && (int)us >= g_sdSlowUs) ? 1 : 0;
        }
    }

    DWORD maxBytes = (DWORD)g_sdMaxMB * 1024u * 1024u;
    if (doLog && g_sdBytesWritten < maxBytes) {
        sdSummarizeActions(actionList, actSum, sizeof(actSum), &actCnt);
        if (e) { e->logged++; if (!e->actionCount) e->actionCount = actCnt; }
        SYSTEMTIME st;
        GetLocalTime(&st);
        DWORD sec = frame / 5;
        sdPrintfLocked("%02d:%02d:%02d.%03d f=%6u (%3u:%02u) [%-16s] %-4s %-42s #%u %s%s %4u us | %s",
                       st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                       frame, sec / 60, sec % 60,
                       player, branch, sname, cnt,
                       oneShot ? "1S " : "", sub ? "SUB " : "",
                       us, actSum);
    } else if (doLog && !g_sdCappedNoted) {
        g_sdCappedNoted = 1;
        sdPrintfLocked("... detail cap reached (%d MB); continuing counters & 30 s summaries ...", g_sdMaxMB);
    }

    DWORD now = GetTickCount();
    if (now - g_sdLastFlushTick >= 5000) {
        g_sdLastFlushTick = now;
        sdFlushBufLocked();
    }
    if (now - g_sdLastSummaryTick >= 30000) {
        g_sdLastSummaryTick = now;
        sdWriteSummaryLocked("30s");
    }
    LeaveCriticalSection(&g_sdCs);
}

static void sdOnExit() {
    if (!g_sdOn || !g_sdCsInit) return;
    EnterCriticalSection(&g_sdCs);
    sdWriteSummaryLocked("exit");
    if (g_sdHandle != INVALID_HANDLE_VALUE) {
        CloseHandle(g_sdHandle);
        g_sdHandle = INVALID_HANDLE_VALUE;
    }
    g_sdOn = 0;
    LeaveCriticalSection(&g_sdCs);
}

static void installScriptDiag() {
    char ini[MAX_PATH];
    aotrPath(ini, "bfme2_accel.ini");
#ifdef AOTR_DIAGBUILD
    int on = (int)GetPrivateProfileIntA("Engine", "ScriptLog", 1, ini);
#else
    int on = (int)GetPrivateProfileIntA("Engine", "ScriptLog", 0, ini);
#endif
    {
        char mk[MAX_PATH];
        if (GetFileAttributesA(aotrPath(mk, "SCRIPTLOG_ON")) != INVALID_FILE_ATTRIBUTES) on = 1;
    }
    if (on <= 0) return;

    // Verify exact prologue at 0x0060C1C9: mov eax, 0x00B8150D; call 0x00A3CEF0
    static const BYTE kExpected[10] = { 0xB8, 0x0D, 0x15, 0xB8, 0x00, 0xE8, 0x1D, 0x0D, 0x43, 0x00 };
    if (memcmp((const void*)(ULONG_PTR)SD_EXEC_VA, kExpected, sizeof(kExpected)) != 0) {
        logf("scriptdiag: OFF - prologue at 0x%08X did not match expected RotWK 2.02 bytes.", SD_EXEC_VA);
        return;
    }

    g_sdMaxPerScript = (int)GetPrivateProfileIntA("Engine", "ScriptLogMaxPerScript", 20, ini);
    g_sdSlowUs       = (int)GetPrivateProfileIntA("Engine", "ScriptLogSlowUs", 500, ini);
    g_sdMaxMB        = (int)GetPrivateProfileIntA("Engine", "ScriptLogMaxMB", 50, ini);
    if (g_sdMaxMB < 1) g_sdMaxMB = 1;
    if (g_sdMaxMB > 500) g_sdMaxMB = 500;
    GetPrivateProfileStringA("Engine", "ScriptLogFilter", "", g_sdFilter, sizeof(g_sdFilter), ini);

    g_sdEnt  = (SdEntry*)VirtualAlloc(NULL, SD_MAX_ENTRIES * sizeof(SdEntry), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_sdHash = (WORD*)VirtualAlloc(NULL, SD_HASH_SIZE * sizeof(WORD), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_sdBuf  = (char*)VirtualAlloc(NULL, SD_BUF_CAP, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!g_sdEnt || !g_sdHash || !g_sdBuf) {
        logf("scriptdiag: OFF - failed to allocate tables.");
        return;
    }

    aotrPath(g_sdFile, "bfme2_accel_scripts.log");
    {
        char prev[MAX_PATH];
        aotrPath(prev, "bfme2_accel_scripts.prev.log");
        DeleteFileA(prev);
        MoveFileA(g_sdFile, prev);
    }
    g_sdHandle = CreateFileA(g_sdFile, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (g_sdHandle == INVALID_HANDLE_VALUE) {
        logf("scriptdiag: OFF - cannot create %s.", g_sdFile);
        return;
    }

    InitializeCriticalSection(&g_sdCs);
    g_sdCsInit = 1;
    QueryPerformanceFrequency(&g_sdFreq);
    g_sdLastFlushTick   = GetTickCount();
    g_sdLastSummaryTick = g_sdLastFlushTick;

    o_sdExecActionList = (tSdExecActionList)makeTrampoline((BYTE*)(ULONG_PTR)SD_EXEC_VA, 5);
    if (!o_sdExecActionList) {
        logf("scriptdiag: OFF - makeTrampoline failed.");
        CloseHandle(g_sdHandle);
        g_sdHandle = INVALID_HANDLE_VALUE;
        return;
    }
    patchJmp((BYTE*)(ULONG_PTR)SD_EXEC_VA, (void*)&hkSdExecActionList, 5);
    g_sdOn = 1;

    sdPrintfLocked("==== RotWK Accelerator WorldBuilder Script Diagnostic Log ====");
    sdPrintfLocked("Hook: ScriptEngine::executeActionList @ 0x%08X (read-only)", SD_EXEC_VA);
    sdPrintfLocked("Settings: ScriptLogMaxPerScript=%d ScriptLogSlowUs=%d ScriptLogMaxMB=%d ScriptLogFilter=\"%s\"",
                   g_sdMaxPerScript, g_sdSlowUs, g_sdMaxMB, g_sdFilter);
    sdPrintfLocked("Columns: Time Frame (MM:SS) [Player] Branch ScriptName #Count Flags Duration | Actions");
    sdFlushBufLocked();

    logf("scriptdiag: ON -> %s (MaxPerScript=%d, SlowUs=%d, Filter=\"%s\").",
         g_sdFile, g_sdMaxPerScript, g_sdSlowUs, g_sdFilter);
}
