/* test_create_buffers_result.c - CreateBuffers() has to return the result of the
 * Unix side to the host, for a 32-bit host as for a 64-bit one.
 *
 * Asks for a buffer on an input channel that does not exist and expects
 * ASE_InvalidParameter (-998), then for input 0 and output 0 and expects
 * ASE_OK. Before the parameter structure had the same layout for both
 * callers, a 32-bit host got ASE_OK for the channel that does not exist.
 *
 * Needs a running JACK server and WineASIO registered in the prefix.
 * Build: i686-w64-mingw32-gcc   -O2 -Wall -o test_create_buffers_result32.exe test_create_buffers_result.c -lole32 -luuid
 *        x86_64-w64-mingw32-gcc -O2 -Wall -o test_create_buffers_result64.exe test_create_buffers_result.c -lole32 -luuid
 * Exit code 0 = both results as expected. */

#include <windows.h>
#include <ole2.h>
#include <stdio.h>

typedef long ASIOBool;
typedef long ASIOError;
typedef struct { ASIOBool isInput; long channelNum; void *buffers[2]; } ASIOBufferInfo;
typedef struct {
    void (*bufferSwitch)(long index, ASIOBool directProcess);
    void (*sampleRateDidChange)(double rate);
    long (*asioMessage)(long selector, long value, void *message, double *opt);
    void *(*bufferSwitchTimeInfo)(void *params, long index, ASIOBool directProcess);
} ASIOCallbacks;

#define ASE_OK               0
#define ASE_InvalidParameter (-998)

/* 32-bit: the IASIO methods are thiscall, the IUnknown methods stdcall. */
#ifdef __i386__
#define ASIOMETHOD __attribute__((thiscall))
#else
#define ASIOMETHOD
#endif

typedef struct IASIO IASIO;
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(IASIO *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(IASIO *);
    ULONG (STDMETHODCALLTYPE *Release)(IASIO *);
    ASIOBool (ASIOMETHOD *Init)(IASIO *, void *sysRef);
    void (ASIOMETHOD *GetDriverName)(IASIO *, char *name);
    long (ASIOMETHOD *GetDriverVersion)(IASIO *);
    void (ASIOMETHOD *GetErrorMessage)(IASIO *, char *string);
    ASIOError (ASIOMETHOD *Start)(IASIO *);
    ASIOError (ASIOMETHOD *Stop)(IASIO *);
    ASIOError (ASIOMETHOD *GetChannels)(IASIO *, long *in, long *out);
    ASIOError (ASIOMETHOD *GetLatencies)(IASIO *, long *in, long *out);
    ASIOError (ASIOMETHOD *GetBufferSize)(IASIO *, long *min, long *max, long *pref, long *gran);
    ASIOError (ASIOMETHOD *CanSampleRate)(IASIO *, double rate);
    ASIOError (ASIOMETHOD *GetSampleRate)(IASIO *, double *rate);
    ASIOError (ASIOMETHOD *SetSampleRate)(IASIO *, double rate);
    ASIOError (ASIOMETHOD *GetClockSources)(IASIO *, void *clocks, long *num);
    ASIOError (ASIOMETHOD *SetClockSource)(IASIO *, long ref);
    ASIOError (ASIOMETHOD *GetSamplePosition)(IASIO *, void *pos, void *ts);
    ASIOError (ASIOMETHOD *GetChannelInfo)(IASIO *, void *info);
    ASIOError (ASIOMETHOD *CreateBuffers)(IASIO *, ASIOBufferInfo *infos, long num, long size, ASIOCallbacks *cb);
    ASIOError (ASIOMETHOD *DisposeBuffers)(IASIO *);
    ASIOError (ASIOMETHOD *ControlPanel)(IASIO *);
    ASIOError (ASIOMETHOD *Future)(IASIO *, long selector, void *opt);
    ASIOError (ASIOMETHOD *OutputReady)(IASIO *);
} IASIOVtbl;
struct IASIO { const IASIOVtbl *lpVtbl; };

/* WineASIO {48D0C522-BFCC-45CC-8B84-17F25F33E6E8}; the driver answers its CLSID as IID */
static const GUID CLSID_WineASIO = { 0x48d0c522, 0xbfcc, 0x45cc, { 0x8b, 0x84, 0x17, 0xf2, 0x5f, 0x33, 0xe6, 0xe8 } };

static void cb_switch(long index, ASIOBool direct) { (void)index; (void)direct; }
static void cb_rate(double rate) { (void)rate; }
static long cb_message(long selector, long value, void *message, double *opt)
{
    (void)selector; (void)value; (void)message; (void)opt;
    return 0;
}
static void *cb_switch_ti(void *params, long index, ASIOBool direct)
{
    (void)index; (void)direct;
    return params;
}

int main(void)
{
    ASIOCallbacks cb = { cb_switch, cb_rate, cb_message, cb_switch_ti };
    ASIOBufferInfo info[2];
    IASIO *asio = NULL;
    long in = 0, out = 0, min = 0, max = 0, pref = 0, gran = 0;
    ASIOError bad, good;
    HRESULT hr;
    int ok;

    setvbuf(stdout, NULL, _IONBF, 0);
    CoInitialize(NULL);
    hr = CoCreateInstance(&CLSID_WineASIO, NULL, CLSCTX_INPROC_SERVER, &CLSID_WineASIO, (void **)&asio);
    if (FAILED(hr) || !asio) { printf("ERROR CoCreateInstance 0x%08lx\n", (unsigned long)hr); return 2; }
    if (!asio->lpVtbl->Init(asio, NULL)) { printf("ERROR Init failed (JACK server running?)\n"); return 2; }
    asio->lpVtbl->GetChannels(asio, &in, &out);
    asio->lpVtbl->GetBufferSize(asio, &min, &max, &pref, &gran);
    printf("INFO %d-bit host, in=%ld out=%ld preferred buffer size=%ld\n", (int)(8 * sizeof(void *)), in, out, pref);

    memset(info, 0, sizeof(info));
    info[0].isInput = 1; info[0].channelNum = in + 1000;
    bad = asio->lpVtbl->CreateBuffers(asio, info, 1, pref, &cb);
    printf("RESULT input channel %ld (does not exist): %ld, expected %d\n", info[0].channelNum, (long)bad, ASE_InvalidParameter);
    if (bad == ASE_OK) asio->lpVtbl->DisposeBuffers(asio);

    memset(info, 0, sizeof(info));
    info[0].isInput = 1; info[0].channelNum = 0;
    info[1].isInput = 0; info[1].channelNum = 0;
    good = asio->lpVtbl->CreateBuffers(asio, info, 2, pref, &cb);
    printf("RESULT input 0 and output 0: %ld, expected %d, buffers %s\n", (long)good, ASE_OK,
           info[0].buffers[0] && info[0].buffers[1] && info[1].buffers[0] && info[1].buffers[1] ? "set" : "missing");
    if (good == ASE_OK) asio->lpVtbl->DisposeBuffers(asio);

    asio->lpVtbl->Release(asio);
    CoUninitialize();
    ok = bad == ASE_InvalidParameter && good == ASE_OK;
    printf("%s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
