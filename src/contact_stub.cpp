// See contact_test.cpp: keeps the game's addresses (0x400000-0xF50000) occupied and starts the test DLL.
#include <windows.h>
#pragma comment(linker, "/SECTION:.data,RWE")
static char g_room[0xB60000] = { 1 };
int main(int argc, char** argv) {
    HMODULE h = LoadLibraryA("contact_test.dll"); int (*f)(int, char**) = h ? (int (*)(int, char**))GetProcAddress(h, "runTest") : 0;
    if (!f) return 9; void (__stdcall *bye)(UINT) = (void (__stdcall*)(UINT))GetProcAddress(GetModuleHandleA("kernel32.dll"), "ExitProcess");
    static char* av[8]; for (int i = 0; i < argc && i < 8; ++i) av[i] = argv[i]; g_room[5] = 1;
    bye(f(argc, argv)); return 0;
}
