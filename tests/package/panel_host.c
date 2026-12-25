/*
 * panel_host.c - an ASIO host that only opens the settings panel
 *
 * Creates the driver through COM and calls ControlPanel(), without Init(), so no
 * JACK server is needed. Prints what ControlPanel() returned (0 = ASE_OK, -1000 =
 * ASE_NotPresent). panel_host.exe <n> calls it n times; it stays for two seconds
 * after each call, as the panel looks up its parent process when it starts.
 *
 *   x86_64-w64-mingw32-gcc -O2 -o panel_host64.exe panel_host.c -lole32 -luuid
 *   i686-w64-mingw32-gcc   -O2 -o panel_host32.exe panel_host.c -lole32 -luuid
 */

#include <windows.h>
#include <objbase.h>
#include <stdio.h>
#include <stdlib.h>

/* The methods of IASIO are thiscall in 32-bit code */
#ifdef __i386__
#define ASIOMETHOD __attribute__((thiscall))
#else
#define ASIOMETHOD
#endif

typedef struct IASIO { void **vtbl; } IASIO;
typedef LONG (ASIOMETHOD *control_panel_t)(IASIO *);
#define VTBL_CONTROL_PANEL 21       /* 3 of IUnknown, then the 19th of IASIO */

static const GUID clsid = { 0x48d0c522, 0xbfcc, 0x45cc, { 0x8b, 0x84, 0x17, 0xf2, 0x5f, 0x33, 0xe6, 0xe8 } };

int main(int argc, char **argv)
{
    int i, calls = argc > 1 ? atoi(argv[1]) : 1;
    IASIO *asio = NULL;
    HRESULT hr;

    setvbuf(stdout, NULL, _IONBF, 0);
    CoInitialize(NULL);
    hr = CoCreateInstance(&clsid, NULL, CLSCTX_INPROC_SERVER, &IID_IUnknown, (void **)&asio);
    if (FAILED(hr)) { printf("ERROR CoCreateInstance 0x%08lx\n", (unsigned long)hr); return 1; }
    for (i = 0; i < calls; i++) {
        printf("ControlPanel %ld\n", (long)((control_panel_t)asio->vtbl[VTBL_CONTROL_PANEL])(asio));
        Sleep(2000);
    }
    return 0;
}
