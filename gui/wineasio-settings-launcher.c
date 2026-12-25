/*
 * WineASIO Settings Launcher
 * 
 * A minimal Windows executable that opens the native Linux wineasio-settings
 * GUI from within Wine applications (like FL Studio). It asks the driver to do
 * so, as the ASIO control panel button of a host does: the driver knows where
 * to look for the panel (docs/ARCHITECTURE.md).
 * 
 * Compile with mingw:
 *   i686-w64-mingw32-gcc -o wineasio-settings.exe wineasio-settings-launcher.c -mwindows -lole32 -luuid
 *   x86_64-w64-mingw32-gcc -o wineasio-settings64.exe wineasio-settings-launcher.c -mwindows -lole32 -luuid
 * 
 * Copyright (C) 2025
 * License: GPL v2+
 */

#include <windows.h>
#include <objbase.h>

/* The methods of IASIO are thiscall in 32-bit code */
#ifdef __i386__
#define ASIOMETHOD __attribute__((thiscall))
#else
#define ASIOMETHOD
#endif

typedef struct IASIO { void **vtbl; } IASIO;
typedef LONG (ASIOMETHOD *control_panel_t)(IASIO *);
#define VTBL_CONTROL_PANEL 21       /* 3 of IUnknown, then the 19th of IASIO */

static const GUID CLSID_WineASIO = { 0x48d0c522, 0xbfcc, 0x45cc,
                                     { 0x8b, 0x84, 0x17, 0xf2, 0x5f, 0x33, 0xe6, 0xe8 } };

/* Without the driver: the panel in one of the two system directories, if it is there */
static BOOL start_without_driver(void)
{
    static const char *const files[][2] = {
        { "\\\\?\\unix\\usr\\bin\\wineasio-settings",        "start.exe /unix /usr/bin/wineasio-settings" },
        { "\\\\?\\unix\\usr\\local\\bin\\wineasio-settings", "start.exe /unix /usr/local/bin/wineasio-settings" },
    };
    PROCESS_INFORMATION pi;
    STARTUPINFOA si = { sizeof(si) };
    char cmd[128];
    int i;

    for (i = 0; i < 2; i++) {
        if (GetFileAttributesA(files[i][0]) == INVALID_FILE_ATTRIBUTES) continue;
        lstrcpyA(cmd, files[i][1]);
        if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) continue;
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        return TRUE;
    }
    return FALSE;
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, 
                   LPSTR lpCmdLine, int nCmdShow)
{
    const char *error = NULL;
    IASIO *asio = NULL;

    (void)hInstance;
    (void)hPrevInstance;
    (void)lpCmdLine;
    (void)nCmdShow;

    CoInitialize(NULL);
    if (FAILED(CoCreateInstance(&CLSID_WineASIO, NULL, CLSCTX_INPROC_SERVER, &IID_IUnknown, (void **)&asio))) {
        if (start_without_driver()) return 0;
        error = "The WineASIO driver could not be loaded.\n\n"
                "Please make sure it is registered in this Wine prefix.";
    } else if (((control_panel_t)asio->vtbl[VTBL_CONTROL_PANEL])(asio) != 0)      /* ASE_OK */
        error = "The program wineasio-settings was not found.\n\n"
                "It is looked for in the bin directory of this Wine installation,\n"
                "in PATH, /usr/bin and /usr/local/bin.";

    if (error) {
        MessageBoxA(NULL, error, "WineASIO Settings", MB_OK | MB_ICONWARNING);
        return 1;
    }

    /* The panel finds this Wine through its parent process when it starts */
    Sleep(3000);
    return 0;
}
