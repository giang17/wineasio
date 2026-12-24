/*
 * WineASIO PE Side - Windows ASIO Interface
 * Copyright (C) 2006 Robert Reif
 * Portions copyright (C) 2007-2013 Various contributors
 * Copyright (C) 2024 WineASIO contributors
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>

#define COBJMACROS
#include <windows.h>

/* Earliest possible debug output - uses OutputDebugStringA which works before CRT init */
#define EARLY_DBG(msg) OutputDebugStringA("[WineASIO-EARLY] " msg "\n")
#include <objbase.h>
#include <olectl.h>
#include <mmsystem.h>
#include <winternl.h>

/* NtQueryVirtualMemory will be loaded dynamically to avoid stdcall decoration issues on 32-bit */
typedef NTSTATUS (WINAPI *NtQueryVirtualMemory_t)(HANDLE, LPCVOID, ULONG, PVOID, SIZE_T, SIZE_T*);
static NtQueryVirtualMemory_t pNtQueryVirtualMemory = NULL;

/* Wine unix call dispatcher - loaded dynamically to avoid import resolution issues on 32-bit WoW64 */
typedef NTSTATUS (WINAPI *wine_unix_call_dispatcher_t)(UINT64, unsigned int, void *);
static wine_unix_call_dispatcher_t p__wine_unix_call_dispatcher = NULL;

#include "unixlib.h"

/*
 * Thiscall wrapper macros for 32-bit ASIO compatibility
 * 
 * ASIO uses the thiscall calling convention on 32-bit Windows, where the
 * 'this' pointer is passed in ECX register instead of on the stack.
 * MSVC-compiled ASIO hosts (like REAPER, Cubase, etc.) expect this.
 * 
 * These wrappers convert thiscall to stdcall by:
 * 1. Popping the return address
 * 2. Pushing ECX (this pointer) onto the stack
 * 3. Pushing the return address back
 * 4. Jumping to the actual function
 *
 * For MinGW cross-compiler, we use naked functions with inline asm.
 * MinGW uses underscore prefix for C symbols on 32-bit Windows.
 */
#ifdef __i386__  /* thiscall wrappers are i386-specific */

/* MinGW uses different assembly syntax than Wine's winegcc */
#define THISCALL(func) __thiscall_ ## func

/* 
 * Define thiscall wrapper using naked function + inline asm
 * This works with MinGW cross-compiler
 * Note: MinGW adds underscore prefix to C symbols, so we use _func
 */
#define DEFINE_THISCALL_WRAPPER(func, args) \
    void __attribute__((naked)) __thiscall_ ## func(void) { \
        __asm__ __volatile__( \
            "popl %%eax\n\t" \
            "pushl %%ecx\n\t" \
            "pushl %%eax\n\t" \
            "jmp _" #func "\n\t" \
            ::: "memory" \
        ); \
    }

#else /* __i386__ */

/* On 64-bit, thiscall is the same as the standard calling convention */
#define THISCALL(func) func
#define DEFINE_THISCALL_WRAPPER(func,args) /* nothing */

#endif /* __i386__ */

/* NTSTATUS definitions for mingw if not available */
#ifndef STATUS_SUCCESS
#define STATUS_SUCCESS ((NTSTATUS)0x00000000L)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif

/* Direct stderr debug output - disabled for production to avoid xruns
 * Enable WINEASIO_DBG_STDERR for debugging init issues only */
#ifdef WINEASIO_DBG_STDERR
#define DBG_STDERR(fmt, ...) do { fprintf(stderr, "[WineASIO-DBG] " fmt "\n", ##__VA_ARGS__); fflush(stderr); } while(0)
#else
#define DBG_STDERR(fmt, ...) do { } while(0)
#endif

/* Debug macros - replace Wine's debug system with simple printf for PE side */
#ifdef WINEASIO_DEBUG
#define TRACE(fmt, ...) do { fprintf(stderr, "wineasio:trace: " fmt, ##__VA_ARGS__); } while(0)
#define WARN(fmt, ...) do { fprintf(stderr, "wineasio:warn: " fmt, ##__VA_ARGS__); } while(0)
#define ERR(fmt, ...) do { fprintf(stderr, "wineasio:err: " fmt, ##__VA_ARGS__); } while(0)
#else
#define TRACE(fmt, ...) do { } while(0)
#define WARN(fmt, ...) do { } while(0)
#define ERR(fmt, ...) do { fprintf(stderr, "wineasio:err: " fmt, ##__VA_ARGS__); } while(0)
#endif

/* 
 * Wine Unix Call interface for mingw
 * These symbols are imported directly from ntdll.dll using dllimport
 */
typedef UINT64 unixlib_handle_t;

/* Our handle - set during initialization */
static unixlib_handle_t wineasio_unix_handle = 0;

/* Wrapper for unix calls - uses dynamically loaded dispatcher */
static inline NTSTATUS wine_unix_call(unixlib_handle_t handle, unsigned int code, void *args)
{
    if (!p__wine_unix_call_dispatcher) {
        ERR("Unix call dispatcher not available!\n");
        return STATUS_UNSUCCESSFUL;
    }
    return p__wine_unix_call_dispatcher(handle, code, args);
}

/* Initialize Wine unix call interface - must be called from DllMain */
static BOOL init_wine_unix_call(HINSTANCE hInstDLL)
{
    NTSTATUS status;
    HMODULE hNtdll;
    wine_unix_call_dispatcher_t *dispatcher_ptr;
    
    DBG_STDERR("init_wine_unix_call: starting initialization");
    
    /* Load ntdll functions dynamically to avoid import resolution issues on 32-bit WoW64 */
    hNtdll = GetModuleHandleA("ntdll.dll");
    if (!hNtdll) {
        ERR("Failed to get ntdll.dll handle\n");
        DBG_STDERR("init_wine_unix_call: FAILED - no ntdll.dll handle");
        return FALSE;
    }
    DBG_STDERR("init_wine_unix_call: got ntdll handle %p", hNtdll);
    
    /* Load __wine_unix_call_dispatcher - it's exported as DATA (a pointer to the dispatcher)
     * GetProcAddress returns the address of the exported variable, which contains the function pointer */
    dispatcher_ptr = (wine_unix_call_dispatcher_t *)GetProcAddress(hNtdll, "__wine_unix_call_dispatcher");
    if (!dispatcher_ptr) {
        ERR("Failed to get __wine_unix_call_dispatcher from ntdll - not running under Wine?\n");
        DBG_STDERR("init_wine_unix_call: FAILED - __wine_unix_call_dispatcher not found");
        return FALSE;
    }
    DBG_STDERR("init_wine_unix_call: dispatcher_ptr = %p", dispatcher_ptr);
    
    /* Dereference to get the actual function pointer */
    p__wine_unix_call_dispatcher = *dispatcher_ptr;
    if (!p__wine_unix_call_dispatcher) {
        ERR("Wine unix call dispatcher is NULL - unix side not loaded?\n");
        DBG_STDERR("init_wine_unix_call: FAILED - dispatcher is NULL");
        return FALSE;
    }
    DBG_STDERR("init_wine_unix_call: p__wine_unix_call_dispatcher = %p", p__wine_unix_call_dispatcher);
    
    /* Load NtQueryVirtualMemory dynamically to avoid stdcall decoration issues on 32-bit */
    pNtQueryVirtualMemory = (NtQueryVirtualMemory_t)GetProcAddress(hNtdll, "NtQueryVirtualMemory");
    if (!pNtQueryVirtualMemory) {
        ERR("Failed to get NtQueryVirtualMemory from ntdll\n");
        DBG_STDERR("init_wine_unix_call: FAILED - NtQueryVirtualMemory not found");
        return FALSE;
    }
    DBG_STDERR("init_wine_unix_call: pNtQueryVirtualMemory = %p", pNtQueryVirtualMemory);
    
    /* Get our unix library handle using NtQueryVirtualMemory with MemoryWineUnixFuncs = 1000 
     * Wine's loader should have already loaded the unix .so for this builtin DLL */
    status = pNtQueryVirtualMemory(GetCurrentProcess(), hInstDLL, 
                                   1000 /* MemoryWineUnixFuncs */, 
                                   &wineasio_unix_handle, 
                                   sizeof(wineasio_unix_handle), NULL);
    if (status) {
        ERR("Failed to get unix library handle, status 0x%lx\n", (unsigned long)status);
        DBG_STDERR("init_wine_unix_call: FAILED - NtQueryVirtualMemory returned 0x%lx", (unsigned long)status);
#ifdef _WIN64
        ERR("Make sure wineasio64.so is in the Wine unix library path\n");
#else
        ERR("Make sure wineasio.so is in the Wine unix library path\n");
#endif
        return FALSE;
    }
    
    DBG_STDERR("init_wine_unix_call: SUCCESS - unix handle = 0x%llx", (unsigned long long)wineasio_unix_handle);
    return TRUE;
}

#define WINEASIO_VERSION 13  /* 1.3 */

/* ASIO type definitions */
typedef struct {
    LONG hi;
    LONG lo;
} ASIOSamples;

typedef struct {
    LONG hi;
    LONG lo;
} ASIOTimeStamp;

/* AsioTimeInfo, ASIOTimeCode and ASIOTime follow the ASIO SDK (asio.h) field
 * for field: hosts read bufferSwitchTimeInfo()'s ASIOTime at the SDK offsets. */
typedef struct {
    double speed;
    ASIOTimeStamp systemTime;
    ASIOSamples samplePosition;
    double sampleRate;
    ULONG flags;
    char reserved[12];
} AsioTimeInfo;

typedef struct {
    double speed;
    ASIOSamples timeCodeSamples;
    ULONG flags;
    char future[64];
} ASIOTimeCode;

typedef struct {
    LONG isInput;
    LONG channelNum;
    void *buffers[2];
} ASIOBufferInfo;

typedef struct {
    LONG channel;
    LONG isInput;
    LONG isActive;
    LONG channelGroup;
    LONG type;
    char name[32];
} ASIOChannelInfo;

typedef struct {
    LONG reserved[4];
    AsioTimeInfo timeInfo;
    ASIOTimeCode timeCode;
} ASIOTime;

C_ASSERT(FIELD_OFFSET(ASIOTime, timeInfo.systemTime) == 24);
C_ASSERT(FIELD_OFFSET(ASIOTime, timeInfo.samplePosition) == 32);
C_ASSERT(FIELD_OFFSET(ASIOTime, timeInfo.sampleRate) == 40);
C_ASSERT(FIELD_OFFSET(ASIOTime, timeInfo.flags) == 48);
C_ASSERT(sizeof(ASIOTime) == 152);

typedef struct {
    void (*bufferSwitch)(LONG bufferIndex, LONG directProcess);
    void (*sampleRateDidChange)(double sRate);
    LONG (*asioMessage)(LONG selector, LONG value, void *message, double *opt);
    ASIOTime* (*bufferSwitchTimeInfo)(ASIOTime *params, LONG bufferIndex, LONG directProcess);
} ASIOCallbacks;

/* Forward declarations */
struct IWineASIO;
typedef struct IWineASIO IWineASIO;
typedef IWineASIO *LPWINEASIO;

/* ASIO interface - uses COM-like structure */
typedef struct IWineASIOVtbl {
    /* IUnknown */
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(LPWINEASIO iface, REFIID riid, void **ppvObject);
    ULONG (STDMETHODCALLTYPE *AddRef)(LPWINEASIO iface);
    ULONG (STDMETHODCALLTYPE *Release)(LPWINEASIO iface);
    /* IASIO */
    LONG (STDMETHODCALLTYPE *Init)(LPWINEASIO iface, void *sysRef);
    void (STDMETHODCALLTYPE *GetDriverName)(LPWINEASIO iface, char *name);
    LONG (STDMETHODCALLTYPE *GetDriverVersion)(LPWINEASIO iface);
    void (STDMETHODCALLTYPE *GetErrorMessage)(LPWINEASIO iface, char *string);
    LONG (STDMETHODCALLTYPE *Start)(LPWINEASIO iface);
    LONG (STDMETHODCALLTYPE *Stop)(LPWINEASIO iface);
    LONG (STDMETHODCALLTYPE *GetChannels)(LPWINEASIO iface, LONG *numInputChannels, LONG *numOutputChannels);
    LONG (STDMETHODCALLTYPE *GetLatencies)(LPWINEASIO iface, LONG *inputLatency, LONG *outputLatency);
    LONG (STDMETHODCALLTYPE *GetBufferSize)(LPWINEASIO iface, LONG *minSize, LONG *maxSize, LONG *preferredSize, LONG *granularity);
    LONG (STDMETHODCALLTYPE *CanSampleRate)(LPWINEASIO iface, double sampleRate);
    LONG (STDMETHODCALLTYPE *GetSampleRate)(LPWINEASIO iface, double *currentRate);
    LONG (STDMETHODCALLTYPE *SetSampleRate)(LPWINEASIO iface, double sampleRate);
    LONG (STDMETHODCALLTYPE *GetClockSources)(LPWINEASIO iface, void *clocks, LONG *numSources);
    LONG (STDMETHODCALLTYPE *SetClockSource)(LPWINEASIO iface, LONG reference);
    LONG (STDMETHODCALLTYPE *GetSamplePosition)(LPWINEASIO iface, ASIOSamples *sPos, ASIOTimeStamp *tStamp);
    LONG (STDMETHODCALLTYPE *GetChannelInfo)(LPWINEASIO iface, ASIOChannelInfo *info);
    LONG (STDMETHODCALLTYPE *CreateBuffers)(LPWINEASIO iface, ASIOBufferInfo *bufferInfos, LONG numChannels, LONG bufferSize, ASIOCallbacks *callbacks);
    LONG (STDMETHODCALLTYPE *DisposeBuffers)(LPWINEASIO iface);
    LONG (STDMETHODCALLTYPE *ControlPanel)(LPWINEASIO iface);
    LONG (STDMETHODCALLTYPE *Future)(LPWINEASIO iface, LONG selector, void *params);
    LONG (STDMETHODCALLTYPE *OutputReady)(LPWINEASIO iface);
} IWineASIOVtbl;

struct IWineASIO {
    const IWineASIOVtbl *lpVtbl;
    LONG ref;
    
    /* Unix handle */
    asio_handle handle;
    
    /* Host callbacks */
    ASIOCallbacks *callbacks;
    BOOL time_info_mode;
    BOOL can_time_code;
    
    /* State */
    LONG num_inputs;
    LONG num_outputs;
    double sample_rate;
    LONG buffer_size;
    
    /* Callback thread */
    HANDLE callback_thread;
    BOOL stop_callback_thread;
    ASIOTime host_time;
    
    /* Configuration */
    struct asio_config config;
    
    /* PE-side audio buffers (Wine 11 WoW64 fix)
     * In Wine 11 WoW64, Unix side runs in 64-bit address space while
     * 32-bit PE code runs in emulated 32-bit space. Buffers must be
     * allocated on PE side to be accessible by 32-bit Windows code. */
    void *pe_audio_buffers;     /* Block of all audio buffers */
    LONG pe_num_buffers;        /* Number of channels */
    LONG pe_buffer_size;        /* Samples per buffer */
};

/* {48D0C522-BFCC-45cc-8B84-17F25F33E6E8} */
static const GUID CLSID_WineASIO = {
    0x48d0c522, 0xbfcc, 0x45cc, { 0x8b, 0x84, 0x17, 0xf2, 0x5f, 0x33, 0xe6, 0xe8 }
};

#define UNIX_CALL(func, params) wine_unix_call(wineasio_unix_handle, unix_##func, params)

/* Environment overrides, as the README documents them and WineASIO upstream reads
 * them: on/off (also 1/0) for switches, decimal numbers for counts and sizes.
 * A value in another format leaves the setting unchanged. */
static void env_switch(const char *name, BOOL *value)
{
    char buf[16];
    DWORD n = GetEnvironmentVariableA(name, buf, sizeof(buf));

    if (!n || n >= sizeof(buf)) return;
    if (!lstrcmpiA(buf, "on") || !lstrcmpA(buf, "1")) *value = TRUE;
    else if (!lstrcmpiA(buf, "off") || !lstrcmpA(buf, "0")) *value = FALSE;
}

static void env_number(const char *name, LONG *value)
{
    char buf[32], *end;
    DWORD n = GetEnvironmentVariableA(name, buf, sizeof(buf));
    long v;

    if (!n || n >= sizeof(buf)) return;
    v = strtol(buf, &end, 10);
    if (end != buf && !*end) *value = v;
}

/* Read configuration from the registry, then let the environment override it */
static void read_config(IWineASIO *This)
{
    HKEY hkey;
    DWORD type, size, value;
    char str_value[256];
    LONG bs;

    /* Set defaults */
    This->config.num_inputs = 16;
    This->config.num_outputs = 16;
    This->config.preferred_bufsize = 1024;
    /* JACK owns the buffer size unless the registry says otherwise; with it
     * off, CreateBuffers() switches the whole JACK server to the host's size. */
    This->config.fixed_bufsize = TRUE;
    This->config.autoconnect = TRUE;
    strcpy(This->config.client_name, "WineASIO");
    This->config.output_buffering = 0;
    This->config.autostart = FALSE;

    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Wine\\WineASIO", 0, KEY_READ, &hkey) == ERROR_SUCCESS) {
        size = sizeof(value);
        if (RegQueryValueExA(hkey, "Number of inputs", NULL, &type, (BYTE*)&value, &size) == ERROR_SUCCESS && type == REG_DWORD)
            This->config.num_inputs = value;
        
        size = sizeof(value);
        if (RegQueryValueExA(hkey, "Number of outputs", NULL, &type, (BYTE*)&value, &size) == ERROR_SUCCESS && type == REG_DWORD)
            This->config.num_outputs = value;
        
        size = sizeof(value);
        if (RegQueryValueExA(hkey, "Preferred buffersize", NULL, &type, (BYTE*)&value, &size) == ERROR_SUCCESS && type == REG_DWORD)
            This->config.preferred_bufsize = value;
        
        size = sizeof(value);
        if (RegQueryValueExA(hkey, "Fixed buffersize", NULL, &type, (BYTE*)&value, &size) == ERROR_SUCCESS && type == REG_DWORD)
            This->config.fixed_bufsize = value ? TRUE : FALSE;
        
        size = sizeof(value);
        if (RegQueryValueExA(hkey, "Connect to hardware", NULL, &type, (BYTE*)&value, &size) == ERROR_SUCCESS && type == REG_DWORD)
            This->config.autoconnect = value ? TRUE : FALSE;
        
        size = sizeof(str_value);
        if (RegQueryValueExA(hkey, "Client name", NULL, &type, (BYTE*)str_value, &size) == ERROR_SUCCESS && type == REG_SZ)
            strncpy(This->config.client_name, str_value, 63);

        size = sizeof(value);
        if (RegQueryValueExA(hkey, "Output buffering", NULL, &type, (BYTE*)&value, &size) == ERROR_SUCCESS && type == REG_DWORD)
            This->config.output_buffering = value;

        size = sizeof(value);
        if (RegQueryValueExA(hkey, "Autostart server", NULL, &type, (BYTE*)&value, &size) == ERROR_SUCCESS && type == REG_DWORD)
            This->config.autostart = value ? TRUE : FALSE;

        RegCloseKey(hkey);
    }

    /* The environment overrides the registry, e.g. per application in a
     * launcher script. */
    env_number("WINEASIO_NUMBER_INPUTS", &This->config.num_inputs);
    env_number("WINEASIO_NUMBER_OUTPUTS", &This->config.num_outputs);
    env_switch("WINEASIO_AUTOSTART_SERVER", &This->config.autostart);
    env_switch("WINEASIO_CONNECT_TO_HARDWARE", &This->config.autoconnect);
    env_switch("WINEASIO_FIXED_BUFFERSIZE", &This->config.fixed_bufsize);
    env_number("WINEASIO_PREFERRED_BUFFERSIZE", &This->config.preferred_bufsize);
    size = GetEnvironmentVariableA("WINEASIO_CLIENT_NAME", str_value, sizeof(This->config.client_name));
    if (size > 0 && size < sizeof(This->config.client_name))
        strcpy(This->config.client_name, str_value);
    /* Output buffering: 0 = the host's output leaves in the same JACK cycle
     * (the host must finish bufferSwitch() within one period), 1 or 2 = one or
     * two periods of pipelining (more time for the host, more latency, both
     * reported by GetLatencies). */
    env_number("WINEASIO_OUTPUT_BUFFERING", &This->config.output_buffering);

    if (This->config.output_buffering < 0 || This->config.output_buffering > 2)
        This->config.output_buffering = 0;
    /* As upstream: the preferred size must be a power of two in the range
     * GetBufferSize() reports, otherwise 1024. */
    bs = This->config.preferred_bufsize;
    if (!(bs >= 16 && bs <= 8192 && !(bs & (bs - 1))))
        This->config.preferred_bufsize = 1024;
}

/* Callback thread — blocks on eventfd via Unix-side poll() instead of Sleep-polling.
 * At 128 samples/48kHz (~2.67ms period), Sleep(1) added up to 1ms jitter and ~1000
 * unnecessary unix_calls/sec. The new approach wakes within microseconds of JACK callback. */
static DWORD WINAPI callback_thread_proc(LPVOID arg)
{
    IWineASIO *This = (IWineASIO *)arg;
    struct asio_wait_callback_params params;

    while (!This->stop_callback_thread) {
        memset(&params, 0, sizeof(params));
        params.handle = This->handle;
        params.timeout_ms = 10;  /* 10ms max wait — allows stop_callback_thread check */

        UNIX_CALL(asio_wait_callback, &params);

        if (params.result != ASE_OK || !This->callbacks)
            continue;

        /* Notifications do not wait for a buffer switch: while the JACK period
         * differs from the size of the host's buffers no cycle is handed over,
         * and the reset request is what ends that state. */
        /* Handle sample rate change */
        if (params.sample_rate_changed) {
            This->sample_rate = params.new_sample_rate;
            This->callbacks->sampleRateDidChange(params.new_sample_rate);
        }

        /* Handle reset request */
        if (params.reset_request) {
            This->callbacks->asioMessage(1 /* kAsioSelectorSupported */, 3 /* kAsioResetRequest */, NULL, NULL);
            This->callbacks->asioMessage(3 /* kAsioResetRequest */, 0, NULL, NULL);
        }

        /* Handle latency change */
        if (params.latency_changed) {
            This->callbacks->asioMessage(1, 6 /* kAsioLatenciesChanged */, NULL, NULL);
            This->callbacks->asioMessage(6, 0, NULL, NULL);
        }

        if (params.buffer_switch_ready) {
            /* Buffer switch */
            if (This->time_info_mode) {
                This->host_time.timeInfo.speed = params.time_info.speed;
                This->host_time.timeInfo.samplePosition.hi = (LONG)(params.time_info.sample_position >> 32);
                This->host_time.timeInfo.samplePosition.lo = (LONG)(params.time_info.sample_position & 0xFFFFFFFF);
                This->host_time.timeInfo.systemTime.hi = (LONG)(params.time_info.system_time >> 32);
                This->host_time.timeInfo.systemTime.lo = (LONG)(params.time_info.system_time & 0xFFFFFFFF);
                This->host_time.timeInfo.sampleRate = params.time_info.sample_rate;
                This->host_time.timeInfo.flags = params.time_info.flags;

                This->callbacks->bufferSwitchTimeInfo(&This->host_time, params.buffer_index, params.direct_process);
            } else {
                This->callbacks->bufferSwitch(params.buffer_index, params.direct_process);
            }

            /* The JACK process thread waits for this before it copies the
             * output half, so the host's output leaves in the same cycle. */
            {
                struct asio_callback_done_params done = { .handle = This->handle, .seq = params.seq,
                                                          .buffer_index = params.buffer_index };
                UNIX_CALL(asio_callback_done, &done);
            }
        }
    }

    /* Leaving: the JACK process thread must not wait for this thread anymore. */
    {
        struct asio_callback_done_params done = { .handle = This->handle, .detach = TRUE };
        UNIX_CALL(asio_callback_done, &done);
    }

    return 0;
}

/* IUnknown methods */
static HRESULT STDMETHODCALLTYPE QueryInterface(LPWINEASIO iface, REFIID riid, void **ppvObject)
{
    if (!ppvObject)
        return E_POINTER;
    
    if (IsEqualGUID(riid, &IID_IUnknown)) {
        *ppvObject = iface;
        iface->lpVtbl->AddRef(iface);
        return S_OK;
    }
    
    *ppvObject = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE AddRef(LPWINEASIO iface)
{
    IWineASIO *This = (IWineASIO *)iface;
    ULONG ref = InterlockedIncrement(&This->ref);
    return ref;
}

static ULONG STDMETHODCALLTYPE Release(LPWINEASIO iface)
{
    IWineASIO *This = (IWineASIO *)iface;
    ULONG ref = InterlockedDecrement(&This->ref);
    
    if (ref == 0) {
        /* Stop callback thread */
        if (This->callback_thread) {
            This->stop_callback_thread = TRUE;
            WaitForSingleObject(This->callback_thread, 5000);
            CloseHandle(This->callback_thread);
        }
        
        /* Close Unix side */
        if (This->handle) {
            struct asio_exit_params params = { .handle = This->handle };
            UNIX_CALL(asio_exit, &params);
        }
        
        HeapFree(GetProcessHeap(), 0, This);
    }
    
    return ref;
}

/* IASIO methods */
LONG STDMETHODCALLTYPE Init(LPWINEASIO iface, void *sysRef)
{
    IWineASIO *This = (IWineASIO *)iface;
    struct asio_init_params params;
    
    /* Read config from registry */
    read_config(This);
    
    /* Initialize Unix side */
    memset(&params, 0, sizeof(params));
    params.config = This->config;
    
    UNIX_CALL(asio_init, &params);
    
    if (params.result != ASE_OK) {
        ERR("Unix init failed: %d\n", params.result);
        return 0;  /* ASIO Init returns 0 on failure */
    }
    
    This->handle = params.handle;
    This->num_inputs = params.input_channels;
    This->num_outputs = params.output_channels;
    This->sample_rate = params.sample_rate;
    
    return 1;  /* Success */
}

void STDMETHODCALLTYPE GetDriverName(LPWINEASIO iface, char *name)
{
    strcpy(name, "WineASIO");
}

LONG STDMETHODCALLTYPE GetDriverVersion(LPWINEASIO iface)
{
    return WINEASIO_VERSION;
}

void STDMETHODCALLTYPE GetErrorMessage(LPWINEASIO iface, char *string)
{
    strcpy(string, "No error");
}

LONG STDMETHODCALLTYPE Start(LPWINEASIO iface)
{
    IWineASIO *This = (IWineASIO *)iface;
    struct asio_start_params params = { .handle = This->handle };

    UNIX_CALL(asio_start, &params);
    
    if (params.result != ASE_OK) {
        ERR("Start failed: %ld\n", params.result);
        return params.result;
    }
    
    /* Start callback thread — it will deliver the first bufferSwitch when
     * JACK's process callback fires. No manual priming needed; the old
     * synchronous bufferSwitch(0, TRUE) here caused a double buffer-switch
     * (once from priming, once from JACK callback) which violates the
     * ASIO specification. */
    This->stop_callback_thread = FALSE;
    This->callback_thread = CreateThread(NULL, 0, callback_thread_proc, This, 0, NULL);

    return ASE_OK;
}

LONG STDMETHODCALLTYPE Stop(LPWINEASIO iface)
{
    IWineASIO *This = (IWineASIO *)iface;
    struct asio_stop_params params = { .handle = This->handle };

    /* Stop callback thread */
    if (This->callback_thread) {
        This->stop_callback_thread = TRUE;
        WaitForSingleObject(This->callback_thread, 5000);
        CloseHandle(This->callback_thread);
        This->callback_thread = NULL;
    }
    
    UNIX_CALL(asio_stop, &params);
    
    return params.result;
}

LONG STDMETHODCALLTYPE GetChannels(LPWINEASIO iface, LONG *numInputChannels, LONG *numOutputChannels)
{
    IWineASIO *This = (IWineASIO *)iface;
    struct asio_get_channels_params params = { .handle = This->handle };

    if (!numInputChannels || !numOutputChannels)
        return ASE_InvalidParameter;
    
    UNIX_CALL(asio_get_channels, &params);
    
    *numInputChannels = params.num_inputs;
    *numOutputChannels = params.num_outputs;
    
    return params.result;
}

LONG STDMETHODCALLTYPE GetLatencies(LPWINEASIO iface, LONG *inputLatency, LONG *outputLatency)
{
    IWineASIO *This = (IWineASIO *)iface;
    struct asio_get_latencies_params params = { .handle = This->handle };

    if (!inputLatency || !outputLatency)
        return ASE_InvalidParameter;
    
    UNIX_CALL(asio_get_latencies, &params);
    
    *inputLatency = params.input_latency;
    *outputLatency = params.output_latency;
    
    return params.result;
}

LONG STDMETHODCALLTYPE GetBufferSize(LPWINEASIO iface, LONG *minSize, LONG *maxSize, LONG *preferredSize, LONG *granularity)
{
    IWineASIO *This = (IWineASIO *)iface;
    struct asio_get_buffer_size_params params = { .handle = This->handle };

    UNIX_CALL(asio_get_buffer_size, &params);
    
    if (minSize) *minSize = params.min_size;
    if (maxSize) *maxSize = params.max_size;
    if (preferredSize) *preferredSize = params.preferred_size;
    if (granularity) *granularity = params.granularity;
    
    return params.result;
}

LONG STDMETHODCALLTYPE CanSampleRate(LPWINEASIO iface, double sampleRate)
{
    IWineASIO *This = (IWineASIO *)iface;
    struct asio_can_sample_rate_params params = { .handle = This->handle, .sample_rate = sampleRate };

    UNIX_CALL(asio_can_sample_rate, &params);
    
    return params.result;
}

LONG STDMETHODCALLTYPE GetSampleRate(LPWINEASIO iface, double *currentRate)
{
    IWineASIO *This = (IWineASIO *)iface;
    struct asio_get_sample_rate_params params = { .handle = This->handle };

    if (!currentRate)
        return ASE_InvalidParameter;
    
    UNIX_CALL(asio_get_sample_rate, &params);
    
    *currentRate = params.sample_rate;
    This->sample_rate = params.sample_rate;
    
    return params.result;
}

LONG STDMETHODCALLTYPE SetSampleRate(LPWINEASIO iface, double sampleRate)
{
    IWineASIO *This = (IWineASIO *)iface;
    struct asio_set_sample_rate_params params = { .handle = This->handle, .sample_rate = sampleRate };

    UNIX_CALL(asio_set_sample_rate, &params);
    
    if (params.result == ASE_OK)
        This->sample_rate = sampleRate;
    
    return params.result;
}

LONG STDMETHODCALLTYPE GetClockSources(LPWINEASIO iface, void *clocks, LONG *numSources)
{
    /* We only have one clock source - JACK */
    if (numSources)
        *numSources = 0;
    
    return ASE_OK;
}

LONG STDMETHODCALLTYPE SetClockSource(LPWINEASIO iface, LONG reference)
{
    /* Only one clock source, ignore */
    return ASE_OK;
}

LONG STDMETHODCALLTYPE GetSamplePosition(LPWINEASIO iface, ASIOSamples *sPos, ASIOTimeStamp *tStamp)
{
    IWineASIO *This = (IWineASIO *)iface;
    struct asio_get_sample_position_params params = { .handle = This->handle };
    
    /* Note: No TRACE here - called frequently during playback */
    
    if (!sPos || !tStamp)
        return ASE_InvalidParameter;
    
    UNIX_CALL(asio_get_sample_position, &params);
    
    sPos->hi = (LONG)(params.sample_position >> 32);
    sPos->lo = (LONG)(params.sample_position & 0xFFFFFFFF);
    tStamp->hi = (LONG)(params.system_time >> 32);
    tStamp->lo = (LONG)(params.system_time & 0xFFFFFFFF);
    
    return params.result;
}

LONG STDMETHODCALLTYPE GetChannelInfo(LPWINEASIO iface, ASIOChannelInfo *info)
{
    IWineASIO *This = (IWineASIO *)iface;
    struct asio_get_channel_info_params params;
    
    if (!info)
        return ASE_InvalidParameter;
    
    memset(&params, 0, sizeof(params));
    params.handle = This->handle;
    params.info.channel = info->channel;
    params.info.is_input = info->isInput;
    
    UNIX_CALL(asio_get_channel_info, &params);
    
    info->isActive = params.info.is_active;
    info->channelGroup = params.info.channel_group;
    info->type = params.info.sample_type;
    strncpy(info->name, params.info.name, 31);
    info->name[31] = 0;
    
    return params.result;
}

LONG STDMETHODCALLTYPE CreateBuffers(LPWINEASIO iface, ASIOBufferInfo *bufferInfos, LONG numChannels, LONG bufferSize, ASIOCallbacks *callbacks)
{
    IWineASIO *This = (IWineASIO *)iface;
    struct asio_create_buffers_params params;
    struct asio_buffer_info *unix_infos;
    int i;
    size_t buffer_bytes;
    
    if (!bufferInfos || !callbacks || numChannels <= 0)
        return ASE_InvalidParameter;
    
    /* Store callbacks */
    This->callbacks = callbacks;
    This->buffer_size = bufferSize;
    
    /* Check for time info support, as the ASIO SDK sample driver does:
     * a host answering 1 to kAsioSupportsTimeInfo (7) expects
     * bufferSwitchTimeInfo() instead of bufferSwitch(). */
    This->time_info_mode = FALSE;
    This->can_time_code = FALSE;
    if (callbacks->asioMessage) {
        if (callbacks->asioMessage(7 /* kAsioSupportsTimeInfo */, 0, NULL, NULL) == 1) {
            This->time_info_mode = TRUE;
            if (callbacks->asioMessage(8 /* kAsioSupportsTimeCode */, 0, NULL, NULL) == 1)
                This->can_time_code = TRUE;
        }
    }
    
    /* Prepare Unix call */
    unix_infos = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, numChannels * sizeof(*unix_infos));
    if (!unix_infos)
        return ASE_NoMemory;
    
    /* 
     * WINE 11 WoW64 FIX: Allocate audio buffers on the PE (Windows) side!
     * 
     * In Wine 11 WoW64, the Unix side runs in 64-bit address space while
     * the 32-bit PE code runs in emulated 32-bit address space. Buffers
     * allocated with calloc() on Unix side have 64-bit addresses that
     * cannot be accessed by 32-bit Windows code.
     * 
     * Solution: Allocate buffers here on PE side using HeapAlloc(), which
     * guarantees 32-bit compatible addresses. Pass these pointers to Unix
     * side for use in JACK callbacks.
     */
    buffer_bytes = sizeof(float) * bufferSize;  /* JACK uses float samples */

    /* Free old PE-side buffers if any */
    if (This->pe_audio_buffers) {
        _aligned_free(This->pe_audio_buffers);
        This->pe_audio_buffers = NULL;
    }

    /* Allocate one big block for all buffers: numChannels * 2 (double-buffer) * buffer_bytes.
     * 64-byte alignment matches JACK buffer alignment for optimal SSE/AVX memcpy
     * in the realtime jack_process_callback. */
    This->pe_audio_buffers = _aligned_malloc(numChannels * 2 * buffer_bytes, 64);
    if (This->pe_audio_buffers)
        memset(This->pe_audio_buffers, 0, numChannels * 2 * buffer_bytes);
    if (!This->pe_audio_buffers) {
        HeapFree(GetProcessHeap(), 0, unix_infos);
        return ASE_NoMemory;
    }
    This->pe_num_buffers = numChannels;
    This->pe_buffer_size = bufferSize;
    
    for (i = 0; i < numChannels; i++) {
        char *base = (char *)This->pe_audio_buffers;
        size_t offset0 = (i * 2) * buffer_bytes;       /* First buffer for this channel */
        size_t offset1 = (i * 2 + 1) * buffer_bytes;   /* Second buffer for this channel */
        
        unix_infos[i].is_input = bufferInfos[i].isInput;
        unix_infos[i].channel_num = bufferInfos[i].channelNum;
        
        /* Set buffer pointers from PE-allocated memory */
        unix_infos[i].buffer_ptr[0] = (UINT64)(UINT_PTR)(base + offset0);
        unix_infos[i].buffer_ptr[1] = (UINT64)(UINT_PTR)(base + offset1);
        
    }
    
    memset(&params, 0, sizeof(params));
    params.handle = This->handle;
    params.num_channels = numChannels;
    params.buffer_size = bufferSize;
    params.buffer_infos = (UINT64)(UINT_PTR)unix_infos;
    
    UNIX_CALL(asio_create_buffers, &params);
    
    /* Copy buffer pointers back to ASIO bufferInfos structure */
    if (params.result == ASE_OK) {
        for (i = 0; i < numChannels; i++) {
            /* Use the PE-side allocated pointers we set earlier */
            bufferInfos[i].buffers[0] = (void *)(UINT_PTR)unix_infos[i].buffer_ptr[0];
            bufferInfos[i].buffers[1] = (void *)(UINT_PTR)unix_infos[i].buffer_ptr[1];
        }
    } else {
        /* Failed - free PE buffers */
        if (This->pe_audio_buffers) {
            _aligned_free(This->pe_audio_buffers);
            This->pe_audio_buffers = NULL;
        }
    }
    
    HeapFree(GetProcessHeap(), 0, unix_infos);

    return params.result;
}

LONG STDMETHODCALLTYPE DisposeBuffers(LPWINEASIO iface)
{
    IWineASIO *This = (IWineASIO *)iface;
    struct asio_dispose_buffers_params params = { .handle = This->handle };
    UNIX_CALL(asio_dispose_buffers, &params);

    /* Free PE-side audio buffers (were allocated in CreateBuffers) */
    if (This->pe_audio_buffers) {
        _aligned_free(This->pe_audio_buffers);
        This->pe_audio_buffers = NULL;
        This->pe_num_buffers = 0;
        This->pe_buffer_size = 0;
    }

    This->callbacks = NULL;

    return params.result;
}

LONG STDMETHODCALLTYPE ControlPanel(LPWINEASIO iface)
{
    IWineASIO *This = (IWineASIO *)iface;
    struct asio_control_panel_params params = { .handle = This->handle };

    UNIX_CALL(asio_control_panel, &params);
    
    return params.result;
}

LONG STDMETHODCALLTYPE Future(LPWINEASIO iface, LONG selector, void *opt)
{
    IWineASIO *This = (IWineASIO *)iface;
    struct asio_future_params params;

    memset(&params, 0, sizeof(params));
    params.handle = This->handle;
    params.selector = selector;
    params.opt = (UINT64)(UINT_PTR)opt;
    
    UNIX_CALL(asio_future, &params);
    
    return params.result;
}

LONG STDMETHODCALLTYPE OutputReady(LPWINEASIO iface)
{
    IWineASIO *This = (IWineASIO *)iface;
    struct asio_output_ready_params params = { .handle = This->handle };
    
    UNIX_CALL(asio_output_ready, &params);
    
    return params.result;
}

/*
 * Define thiscall wrappers for all ASIO methods (32-bit only)
 * IUnknown methods (QueryInterface, AddRef, Release) use stdcall, not thiscall
 * ASIO methods use thiscall on 32-bit Windows
 */
DEFINE_THISCALL_WRAPPER(Init, 8)
DEFINE_THISCALL_WRAPPER(GetDriverName, 8)
DEFINE_THISCALL_WRAPPER(GetDriverVersion, 4)
DEFINE_THISCALL_WRAPPER(GetErrorMessage, 8)
DEFINE_THISCALL_WRAPPER(Start, 4)
DEFINE_THISCALL_WRAPPER(Stop, 4)
DEFINE_THISCALL_WRAPPER(GetChannels, 12)
DEFINE_THISCALL_WRAPPER(GetLatencies, 12)
DEFINE_THISCALL_WRAPPER(GetBufferSize, 20)
DEFINE_THISCALL_WRAPPER(CanSampleRate, 12)
DEFINE_THISCALL_WRAPPER(GetSampleRate, 8)
DEFINE_THISCALL_WRAPPER(SetSampleRate, 12)
DEFINE_THISCALL_WRAPPER(GetClockSources, 12)
DEFINE_THISCALL_WRAPPER(SetClockSource, 8)
DEFINE_THISCALL_WRAPPER(GetSamplePosition, 12)
DEFINE_THISCALL_WRAPPER(GetChannelInfo, 8)
DEFINE_THISCALL_WRAPPER(CreateBuffers, 20)
DEFINE_THISCALL_WRAPPER(DisposeBuffers, 4)
DEFINE_THISCALL_WRAPPER(ControlPanel, 4)
DEFINE_THISCALL_WRAPPER(Future, 12)
DEFINE_THISCALL_WRAPPER(OutputReady, 4)

/* VTable - uses thiscall wrappers for ASIO methods on 32-bit */
static const IWineASIOVtbl WineASIO_Vtbl = {
    /* IUnknown methods - use stdcall (no wrapper needed) */
    QueryInterface,
    AddRef,
    Release,
    /* ASIO methods - use thiscall wrappers on 32-bit */
    (void*)THISCALL(Init),
    (void*)THISCALL(GetDriverName),
    (void*)THISCALL(GetDriverVersion),
    (void*)THISCALL(GetErrorMessage),
    (void*)THISCALL(Start),
    (void*)THISCALL(Stop),
    (void*)THISCALL(GetChannels),
    (void*)THISCALL(GetLatencies),
    (void*)THISCALL(GetBufferSize),
    (void*)THISCALL(CanSampleRate),
    (void*)THISCALL(GetSampleRate),
    (void*)THISCALL(SetSampleRate),
    (void*)THISCALL(GetClockSources),
    (void*)THISCALL(SetClockSource),
    (void*)THISCALL(GetSamplePosition),
    (void*)THISCALL(GetChannelInfo),
    (void*)THISCALL(CreateBuffers),
    (void*)THISCALL(DisposeBuffers),
    (void*)THISCALL(ControlPanel),
    (void*)THISCALL(Future),
    (void*)THISCALL(OutputReady)
};

/* Create WineASIO instance */
HRESULT WINAPI WineASIOCreateInstance(REFIID riid, LPVOID *ppobj)
{
    IWineASIO *pAsio;
    
    if (!ppobj)
        return E_POINTER;

    *ppobj = NULL;

    pAsio = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*pAsio));
    if (!pAsio)
        return E_OUTOFMEMORY;

    pAsio->lpVtbl = &WineASIO_Vtbl;
    pAsio->ref = 1;

    *ppobj = pAsio;
    return S_OK;
}

/*
 * ClassFactory
 */
typedef struct {
    const IClassFactoryVtbl *lpVtbl;
    LONG ref;
} IClassFactoryImpl;

static HRESULT WINAPI CF_QueryInterface(LPCLASSFACTORY iface, REFIID riid, LPVOID *ppobj)
{
    if (ppobj == NULL)
        return E_POINTER;
    *ppobj = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI CF_AddRef(LPCLASSFACTORY iface)
{
    IClassFactoryImpl *This = (IClassFactoryImpl *)iface;
    return InterlockedIncrement(&This->ref);
}

static ULONG WINAPI CF_Release(LPCLASSFACTORY iface)
{
    IClassFactoryImpl *This = (IClassFactoryImpl *)iface;
    return InterlockedDecrement(&This->ref);
}

static HRESULT WINAPI CF_CreateInstance(LPCLASSFACTORY iface, LPUNKNOWN pOuter, REFIID riid, LPVOID *ppobj)
{
    if (pOuter)
        return CLASS_E_NOAGGREGATION;
    
    if (ppobj == NULL)
        return E_INVALIDARG;
    
    *ppobj = NULL;
    return WineASIOCreateInstance(riid, ppobj);
}

static HRESULT WINAPI CF_LockServer(LPCLASSFACTORY iface, BOOL dolock)
{
    return S_OK;
}

static const IClassFactoryVtbl CF_Vtbl = {
    CF_QueryInterface,
    CF_AddRef,
    CF_Release,
    CF_CreateInstance,
    CF_LockServer
};

static IClassFactoryImpl WINEASIO_CF = { &CF_Vtbl, 1 };

/*
 * DLL exports
 */
HRESULT WINAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void **ppv)
{
    DBG_STDERR(">>> DllGetClassObject called");

    if (ppv == NULL)
        return E_INVALIDARG;
    
    *ppv = NULL;
    
    if (!IsEqualIID(riid, &IID_IClassFactory) && !IsEqualIID(riid, &IID_IUnknown))
        return E_NOINTERFACE;
    
    if (IsEqualGUID(rclsid, &CLSID_WineASIO)) {
        CF_AddRef((IClassFactory *)&WINEASIO_CF);
        *ppv = &WINEASIO_CF;
        return S_OK;
    }
    
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllCanUnloadNow(void)
{
    return S_FALSE;
}

/*
 * DllRegisterServer - Register the COM class and ASIO driver
 */
HRESULT WINAPI DllRegisterServer(void)
{
    HKEY hkey, hsubkey;
    LONG rc;
    char clsid_str[] = "{48D0C522-BFCC-45CC-8B84-17F25F33E6E8}";
    char module_path[MAX_PATH];
    
#ifdef _WIN64
    const char *dll_name = "wineasio64.dll";
#else
    const char *dll_name = "wineasio.dll";
#endif
    
    /* Register COM class under HKEY_CLASSES_ROOT\CLSID\{...} */
    rc = RegCreateKeyExA(HKEY_CLASSES_ROOT, 
                         "CLSID\\{48D0C522-BFCC-45CC-8B84-17F25F33E6E8}",
                         0, NULL, 0, KEY_WRITE, NULL, &hkey, NULL);
    if (rc != ERROR_SUCCESS) {
        ERR("Failed to create CLSID key: %ld\n", rc);
        return SELFREG_E_CLASS;
    }
    
    /* Set default value to class name */
    RegSetValueExA(hkey, NULL, 0, REG_SZ, (const BYTE*)"WineASIO Driver", 16);
    
    /* Create InprocServer32 subkey */
    rc = RegCreateKeyExA(hkey, "InprocServer32", 0, NULL, 0, KEY_WRITE, NULL, &hsubkey, NULL);
    if (rc == ERROR_SUCCESS) {
        /* Set default value to DLL path */
        GetSystemDirectoryA(module_path, MAX_PATH);
        strcat(module_path, "\\");
        strcat(module_path, dll_name);
        RegSetValueExA(hsubkey, NULL, 0, REG_SZ, (const BYTE*)module_path, strlen(module_path) + 1);
        
        /* Set threading model */
        RegSetValueExA(hsubkey, "ThreadingModel", 0, REG_SZ, (const BYTE*)"Apartment", 10);
        RegCloseKey(hsubkey);
    }
    RegCloseKey(hkey);
    
    /* Register ASIO driver under HKEY_LOCAL_MACHINE\Software\ASIO\WineASIO */
    rc = RegCreateKeyExA(HKEY_LOCAL_MACHINE, "Software\\ASIO\\WineASIO",
                         0, NULL, 0, KEY_WRITE, NULL, &hkey, NULL);
    if (rc == ERROR_SUCCESS) {
        RegSetValueExA(hkey, "CLSID", 0, REG_SZ, (const BYTE*)clsid_str, strlen(clsid_str) + 1);
        RegSetValueExA(hkey, "Description", 0, REG_SZ, (const BYTE*)"WineASIO Driver", 16);
        RegCloseKey(hkey);
    }
    
    return S_OK;
}

/*
 * DllUnregisterServer - Unregister the COM class and ASIO driver
 */
HRESULT WINAPI DllUnregisterServer(void)
{
    /* Delete ASIO driver key */
    RegDeleteKeyA(HKEY_LOCAL_MACHINE, "Software\\ASIO\\WineASIO");
    
    /* Delete COM class registration */
    RegDeleteKeyA(HKEY_CLASSES_ROOT, "CLSID\\{48D0C522-BFCC-45CC-8B84-17F25F33E6E8}\\InprocServer32");
    RegDeleteKeyA(HKEY_CLASSES_ROOT, "CLSID\\{48D0C522-BFCC-45CC-8B84-17F25F33E6E8}");
    
    return S_OK;
}

BOOL WINAPI DllMain(HINSTANCE hInstDLL, DWORD fdwReason, LPVOID lpvReserved)
{
    /* Very first thing - output debug before anything else */
    EARLY_DBG("DllMain entered");
    
    DBG_STDERR("DllMain: hInstDLL=%p fdwReason=%lx", hInstDLL, fdwReason);
    
    switch (fdwReason) {
    case DLL_PROCESS_ATTACH:
        EARLY_DBG("DllMain: DLL_PROCESS_ATTACH");
        DBG_STDERR("DllMain: DLL_PROCESS_ATTACH - calling DisableThreadLibraryCalls");
        DisableThreadLibraryCalls(hInstDLL);
        DBG_STDERR("DllMain: calling init_wine_unix_call");
        if (!init_wine_unix_call(hInstDLL)) {
            ERR("Failed to load Unix library\n");
            DBG_STDERR("DllMain: init_wine_unix_call FAILED");
            return FALSE;
        }
        DBG_STDERR("DllMain: init_wine_unix_call succeeded");
        break;
    case DLL_PROCESS_DETACH:
        EARLY_DBG("DllMain: DLL_PROCESS_DETACH");
        break;
    }
    EARLY_DBG("DllMain returning TRUE");
    return TRUE;
}