// aotr_accdir.h - one accelerator folder, never two (build 206). Used by tapi32.dll (aotr_accel.cpp aotrSetDir) and by
// d3d9.dll (d3d9_select.cpp selPrepare); plain Win32, no C runtime, so the selector can use it as well.
//
// The release zip carries its folder "accelerator" beside game.dat, so a player extracts it into the game folder
// (...\AgeoftheRing\rotwk\accelerator). The accelerator's own folder is beside the mod's folder
// (...\AgeoftheRing\accelerator, build 177). Builds 168-205 moved an older folder there only while the new one did not
// exist yet - so from the first UPDATE on, every new zip left a second folder in rotwk that was never moved: d3d9.dll
// took DXVK from rotwk\accelerator\dxvk (its fallback) while the settings, the log and the caches were read from
// AgeoftheRing\accelerator (a tester's log of 2026-12-07 showed exactly that), and a dxvk.conf or a bfme2_accel.ini
// edited in rotwk did nothing.
//
// Now an older folder that is there at start is MERGED into the accelerator folder and then removed:
//   - a file the accelerator folder does not have is moved there;
//   - a file both have: the newer one (last written) is kept - a new zip's DXVK, dxvk.conf, README; for texcache and
//     DXVK's cache files the content is the same or simply refreshed;
//   - except bfme2_accel.ini and dxvk_trial.ini: the accelerator folder's own are the player's settings and what
//     was learned about this PC, so they stay; the other ini is kept beside them as "bfme2_accel (from <folder>).ini"
//     so nothing a player wrote is lost;
//   - a log both have is kept beside it as "bfme2_accel (from <folder>).log";
//   - a file that cannot be moved (in use) stays where it is and is tried again at the next start.
// The emptied folders are removed. Whichever of the two DLLs starts first does it; the other finds nothing left.
#pragma once

struct AccMerge { int moved, replaced, kept, failed; };

static bool accIsName(const char* a, const char* b) { return !lstrcmpiA(a, b); }
static bool accEndsWith(const char* s, const char* tail) {
    int n = lstrlenA(s), m = lstrlenA(tail);
    return n >= m && !lstrcmpiA(s + n - m, tail);
}

// "bfme2_accel.ini" -> "bfme2_accel (from rotwk).ini"
static void accAsideName(char* out, int cap, const char* dir, const char* name, const char* tag) {
    char stem[MAX_PATH]; lstrcpynA(stem, name, MAX_PATH);
    const char* ext = "";
    for (int i = lstrlenA(stem) - 1; i > 0; --i) if (stem[i] == '.') { ext = name + i; stem[i] = 0; break; }
    if (lstrlenA(dir) + lstrlenA(stem) + lstrlenA(tag) + lstrlenA(ext) + 12 >= cap) { out[0] = 0; return; }
    wsprintfA(out, "%s\\%s (from %s)%s", dir, stem, tag, ext);
}

static void accMergeDir(const char* from, const char* to, const char* tag, AccMerge* r, int depth) {
    if (depth > 4 || lstrlenA(from) > MAX_PATH - 40 || lstrlenA(to) > MAX_PATH - 40) return;
    CreateDirectoryA(to, NULL);
    char pat[MAX_PATH + 8]; wsprintfA(pat, "%s\\*", from);
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (accIsName(fd.cFileName, ".") || accIsName(fd.cFileName, "..")) continue;
        if (lstrlenA(fd.cFileName) > 120) { ++r->failed; continue; }
        char src[MAX_PATH + 160], dst[MAX_PATH + 160];
        wsprintfA(src, "%s\\%s", from, fd.cFileName); wsprintfA(dst, "%s\\%s", to, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (GetFileAttributesA(dst) == INVALID_FILE_ATTRIBUTES) { if (MoveFileExA(src, dst, MOVEFILE_COPY_ALLOWED)) { ++r->moved; continue; } }
            accMergeDir(src, dst, tag, r, depth + 1);
            RemoveDirectoryA(src);                                            // only goes when it is empty
            continue;
        }
        WIN32_FILE_ATTRIBUTE_DATA d;
        if (!GetFileAttributesExA(dst, GetFileExInfoStandard, &d)) {         // the accelerator folder has no such file
            if (MoveFileExA(src, dst, MOVEFILE_COPY_ALLOWED)) ++r->moved; else ++r->failed;
            continue;
        }
        bool settings = depth == 0 && (accIsName(fd.cFileName, "bfme2_accel.ini") || accIsName(fd.cFileName, "dxvk_trial.ini"));
        bool log = depth == 0 && accEndsWith(fd.cFileName, ".log");
        if (settings || log) {                                               // the active folder's own stays; the other is kept beside it
            char aside[MAX_PATH + 200]; accAsideName(aside, sizeof(aside), to, fd.cFileName, tag);
            if (aside[0] && MoveFileExA(src, aside, MOVEFILE_COPY_ALLOWED | MOVEFILE_REPLACE_EXISTING)) ++r->kept; else ++r->failed;
            continue;
        }
        if (CompareFileTime(&fd.ftLastWriteTime, &d.ftLastWriteTime) > 0) {  // newer: it replaces the accelerator folder's
            if (MoveFileExA(src, dst, MOVEFILE_COPY_ALLOWED | MOVEFILE_REPLACE_EXISTING)) ++r->replaced; else ++r->failed;
        } else {                                                             // older or the same: the accelerator folder's stays
            if (DeleteFileA(src)) ++r->kept; else ++r->failed;
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

// Brings `old` into `acc`: moved whole when `acc` is not there yet (as before), else merged. Returns true when
// something was done; `note` (may be NULL) gets one line for the log.
static bool accAdopt(const char* old, const char* acc, char* note, int noteCap) {
    if (!lstrcmpiA(old, acc)) return false;
    DWORD at = GetFileAttributesA(old);
    if (at == INVALID_FILE_ATTRIBUTES || !(at & FILE_ATTRIBUTE_DIRECTORY)) return false;
    // the folder's own name and its parent's, for the "(from ...)" names: rotwk\accelerator -> "rotwk"
    char tag[64] = "older folder";
    {
        char p[MAX_PATH]; lstrcpynA(p, old, MAX_PATH);
        int L = lstrlenA(p); while (L && p[L - 1] == '\\') p[--L] = 0;
        while (L && p[L - 1] != '\\') --L;                                   // drop the last part (accelerator / BFME2 Accelerator)
        if (L) { p[L - 1] = 0; int s = L - 1; while (s && p[s - 1] != '\\') --s; if (p[s] && lstrlenA(p + s) < 60) lstrcpynA(tag, p + s, 64); }
    }
    if (GetFileAttributesA(acc) == INVALID_FILE_ATTRIBUTES) {
        if (MoveFileExA(old, acc, MOVEFILE_COPY_ALLOWED)) {
            if (note && noteCap > 0 && lstrlenA(old) + lstrlenA(acc) + 64 < noteCap) wsprintfA(note, "the accelerator folder %s was moved to %s", old, acc);
            return true;
        }
        return false;
    }
    AccMerge r = { 0, 0, 0, 0 };
    accMergeDir(old, acc, tag, &r, 0);
    RemoveDirectoryA(old);
    bool gone = GetFileAttributesA(old) == INVALID_FILE_ATTRIBUTES;
    if (note && noteCap > 0 && lstrlenA(old) + lstrlenA(acc) + 220 < noteCap)
        wsprintfA(note, "a second accelerator folder %s was merged into %s (%d files moved, %d replaced by newer ones, %d of the same or older left out or kept aside as \"(from %s)\", %d could not be moved%s)",
                  old, acc, r.moved, r.replaced, r.kept, tag, r.failed, gone ? "; the folder is gone" : " - they are tried again at the next start");
    return true;
}
