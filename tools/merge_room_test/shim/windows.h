// Just enough Win32 for resort_test.cpp as a 32-bit Linux program
#pragma once
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>
#include <ucontext.h>
#include <math.h>
typedef uint32_t DWORD; typedef int32_t LONG; typedef unsigned int UINT; typedef uint8_t BYTE; typedef uint16_t WORD; typedef int BOOL; typedef int64_t LONG64, LONGLONG; typedef uint64_t ULONG64; typedef uintptr_t ULONG_PTR; typedef void* HANDLE; typedef void* HMODULE; typedef size_t SIZE_T; typedef unsigned long ULONG; typedef void *LPVOID;
union LARGE_INTEGER { LONG64 QuadPart; };
#define TRUE 1
#define FALSE 0
#define WINAPI __stdcall
#define MAX_PATH 260
#define PAGE_EXECUTE_READWRITE 7
#define PAGE_READWRITE 3
#define PAGE_READONLY 1
#define MEM_COMMIT 0
#define MEM_RESERVE 0
#define EXCEPTION_EXECUTE_HANDLER 1
static BOOL VirtualProtect(void* p, SIZE_T n, DWORD f, DWORD* o) { *o = 7; uintptr_t a = (uintptr_t)p & ~4095u; return mprotect((void*)a, ((uintptr_t)p + n - a + 4095) & ~4095u, f) == 0; }
static void* VirtualAlloc(void* p, SIZE_T n, DWORD, DWORD f) { void* r = mmap(p, n, 7, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); return r == MAP_FAILED ? 0 : r; }
static BOOL QueryPerformanceCounter(LARGE_INTEGER* q) { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); q->QuadPart = t.tv_sec * 1000000000LL + t.tv_nsec; return 1; }
static BOOL QueryPerformanceFrequency(LARGE_INTEGER* q) { q->QuadPart = 1000000000; return 1; }
static HANDLE GetCurrentProcess() { return 0; }
static void FlushInstructionCache(HANDLE, const void*, SIZE_T) {}
static void TerminateProcess(HANDLE, UINT c) { fflush(stdout); _exit(c); }
static LONG InterlockedIncrement(volatile LONG* p) { return __sync_add_and_fetch(p, 1); }
static LONG InterlockedExchange(volatile LONG* p, LONG v) { return __sync_lock_test_and_set(p, v); }
static LONG InterlockedExchangeAdd(volatile LONG* p, LONG v) { return __sync_fetch_and_add(p, v); }
static UINT GetPrivateProfileIntA(const char*, const char*, int d, const char*) { return d; }
static int wsprintfA(char* o, const char* f, ...) { va_list a; va_start(a, f); int n = vsprintf(o, f, a); va_end(a); return n; }
static char* lstrcatA(char* a, const char* b) { return strcat(a, b); }
static void Sleep(DWORD ms) { usleep(ms * 1000); }
#define _snprintf snprintf
#include <x86intrin.h>
struct IMAGE_DOS_HEADER { BYTE x[60]; LONG e_lfanew; };
struct IMAGE_FILE_HEADER { WORD Machine, NumberOfSections; DWORD a, b, c; WORD SizeOfOptionalHeader, Characteristics; };
struct IMAGE_NT_HEADERS32 { DWORD Signature; IMAGE_FILE_HEADER FileHeader; BYTE opt[224]; };
struct IMAGE_SECTION_HEADER { BYTE Name[8]; DWORD VirtualSize, VirtualAddress, SizeOfRawData, PointerToRawData, r[3], ch; };
#define IMAGE_FIRST_SECTION(n) ((IMAGE_SECTION_HEADER*)((BYTE*)(n) + 24 + (n)->FileHeader.SizeOfOptionalHeader))
struct ER_ { DWORD ExceptionCode; DWORD ExceptionInformation[2]; }; struct CR_ { DWORD Eip, Eax, Ecx, Edx, Esi, Edi, Ebx, Ebp, Esp; };
struct EXCEPTION_POINTERS { ER_* ExceptionRecord; CR_* ContextRecord; };
static LONG (__stdcall *g_veh)(EXCEPTION_POINTERS*);
static void sh_(int s, siginfo_t* i, void* u) { greg_t* g = ((ucontext_t*)u)->uc_mcontext.gregs; ER_ e = { (DWORD)s, { 0, (DWORD)(uintptr_t)i->si_addr } }; CR_ c = { (DWORD)g[REG_EIP], (DWORD)g[REG_EAX], (DWORD)g[REG_ECX], (DWORD)g[REG_EDX], (DWORD)g[REG_ESI], (DWORD)g[REG_EDI], (DWORD)g[REG_EBX], (DWORD)g[REG_EBP], (DWORD)g[REG_ESP] }; EXCEPTION_POINTERS p = { &e, &c }; g_veh(&p); }
static void AddVectoredExceptionHandler(int, LONG (__stdcall *f)(EXCEPTION_POINTERS*)) { g_veh = f; struct sigaction a; memset(&a, 0, sizeof a); a.sa_sigaction = sh_; a.sa_flags = SA_SIGINFO | SA_ONSTACK; static char st[65536]; stack_t k = { st, 0, sizeof st }; sigaltstack(&k, 0); sigaction(SIGSEGV, &a, 0); sigaction(SIGILL, &a, 0); sigaction(SIGFPE, &a, 0); }
#undef __try
#define __try if(1)
#define __except(x) else
