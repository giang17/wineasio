/* asio_bufsize.c - an ASIO host that checks what an ASIO driver does to its
 * buffers when the JACK period is not the size the buffers were created with.
 *
 * Creates four buffers in the order input 0, output 0, input 1, output 1 and
 * writes a sawtooth that continues from call to call into both outputs. The
 * driver only reads output halves, so the host keeps a copy of what it wrote
 * and compares both halves of both outputs with it at the start of every
 * bufferSwitch(). A difference is a write of the driver outside the input half
 * it was to fill ("foreign write"): with the buffers in this order, an input
 * copy longer than a half runs into the output halves behind it.
 *
 * Modes:
 *   ignore     keep the buffers whatever the driver requests
 *   follow     on kAsioResetRequest: Stop, DisposeBuffers, GetBufferSize,
 *              CreateBuffers with the new preferred size, Start (as a DAW does)
 *   wrongsize  CreateBuffers with twice the preferred size and report the
 *              result; when the driver accepts it, run like "ignore"
 *
 * Runs until the stop file exists (at most 60 s). At the end the process heap
 * is validated, since the last input half is followed by the end of the block.
 *
 * Usage: wine asio_bufsize.exe <stop-file as a Windows path> <mode>
 * Build: x86_64-w64-mingw32-gcc -O2 -Wall -o asio_bufsize64.exe asio_bufsize.c -lole32 -luuid
 *        i686-w64-mingw32-gcc   ... (32-bit: the ASIO methods are thiscall there)
 * Driven by run.sh. */

#include <windows.h>
#include <ole2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef long ASIOBool;
typedef long ASIOError;
typedef long ASIOSampleType;
typedef struct { unsigned long hi, lo; } ASIOSamples;
typedef struct { unsigned long hi, lo; } ASIOTimeStamp;

typedef struct { ASIOBool isInput; long channelNum; void *buffers[2]; } ASIOBufferInfo;
typedef struct { long channel; ASIOBool isInput; ASIOBool isActive; long channelGroup;
                 ASIOSampleType type; char name[32]; } ASIOChannelInfo;
typedef struct { double speed; ASIOTimeStamp systemTime; ASIOSamples samplePosition;
                 double sampleRate; unsigned long flags; char reserved[12]; } AsioTimeInfo;
typedef struct { double speed; ASIOSamples timeCodeSamples; unsigned long flags;
                 char future[64]; } ASIOTimeCode;
typedef struct { long reserved[4]; AsioTimeInfo timeInfo; ASIOTimeCode timeCode; } ASIOTime;
typedef struct {
    void (*bufferSwitch)(long index, ASIOBool directProcess);
    void (*sampleRateDidChange)(double rate);
    long (*asioMessage)(long selector, long value, void *message, double *opt);
    ASIOTime *(*bufferSwitchTimeInfo)(ASIOTime *params, long index, ASIOBool directProcess);
} ASIOCallbacks;

#define kAsioSelectorSupported 1
#define kAsioEngineVersion     2
#define kAsioResetRequest      3
#define kAsioBufferSizeChange  4
#define kAsioResyncRequest     5
#define kAsioLatenciesChanged  6
#define kAsioSupportsTimeInfo  7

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
    ASIOError (ASIOMETHOD *GetSamplePosition)(IASIO *, ASIOSamples *pos, ASIOTimeStamp *ts);
    ASIOError (ASIOMETHOD *GetChannelInfo)(IASIO *, ASIOChannelInfo *info);
    ASIOError (ASIOMETHOD *CreateBuffers)(IASIO *, ASIOBufferInfo *infos, long num,
                                                 long size, ASIOCallbacks *cb);
    ASIOError (ASIOMETHOD *DisposeBuffers)(IASIO *);
    ASIOError (ASIOMETHOD *ControlPanel)(IASIO *);
    ASIOError (ASIOMETHOD *Future)(IASIO *, long selector, void *opt);
    ASIOError (ASIOMETHOD *OutputReady)(IASIO *);
} IASIOVtbl;
struct IASIO { const IASIOVtbl *lpVtbl; };

/* WineASIO {48D0C522-BFCC-45CC-8B84-17F25F33E6E8} */
static const GUID CLSID_WineASIO = { 0x48d0c522, 0xbfcc, 0x45cc,
                                     { 0x8b, 0x84, 0x17, 0xf2, 0x5f, 0x33, 0xe6, 0xe8 } };
static const GUID IID_IUnknown_L = { 0, 0, 0, { 0xc0, 0, 0, 0, 0, 0, 0, 0x46 } };

#define SAW_PERIOD 480          /* samples; never exactly 0, so 0 means silence */
#define MAX_SIZE   8192
#define N_OUT      2

static ASIOBufferInfo bufinfo[4];           /* input 0, output 0, input 1, output 1 */
static const int out_slot[N_OUT] = { 1, 3 };
static float shadow[N_OUT][2][MAX_SIZE];    /* what the host wrote into each output half */
static long bufsize;
static unsigned long long saw_pos;
static volatile LONG cycles, foreign_events, foreign_samples, first_foreign_cycle = -1;
static volatile LONG reset_requests, reset_pending;

static float saw(unsigned long long n)
{
    return (((n % SAW_PERIOD) + 0.5f) / SAW_PERIOD - 0.5f) * 0.5f;
}

static void process(long index)
{
    long c = InterlockedIncrement(&cycles), i, bad;
    int o, h;

    for (o = 0; o < N_OUT; o++)
        for (h = 0; h < 2; h++)
        {
            float *buf = bufinfo[out_slot[o]].buffers[h];

            if (!memcmp(buf, shadow[o][h], bufsize * sizeof(float))) continue;
            for (i = bad = 0; i < bufsize; i++)
                if (memcmp(&buf[i], &shadow[o][h][i], sizeof(float))) bad++;
            InterlockedIncrement(&foreign_events);
            InterlockedExchangeAdd(&foreign_samples, bad);
            InterlockedCompareExchange(&first_foreign_cycle, c, -1);
            memcpy(shadow[o][h], buf, bufsize * sizeof(float));
        }

    for (i = 0; i < bufsize; i++)
    {
        float v = saw(saw_pos + i);
        for (o = 0; o < N_OUT; o++)
            ((float *)bufinfo[out_slot[o]].buffers[index])[i] = shadow[o][index][i] = v;
    }
    saw_pos += bufsize;
}

static void cb_switch(long index, ASIOBool direct) { (void)direct; process(index); }
static ASIOTime *cb_switch_ti(ASIOTime *t, long index, ASIOBool direct)
{
    (void)direct;
    process(index);
    return t;
}
static void cb_rate(double rate) { (void)rate; }

static long cb_message(long selector, long value, void *message, double *opt)
{
    (void)message; (void)opt;
    switch (selector)
    {
    case kAsioSelectorSupported:
        return value == kAsioEngineVersion || value == kAsioResetRequest
            || value == kAsioResyncRequest || value == kAsioLatenciesChanged
            || value == kAsioSupportsTimeInfo;
    case kAsioEngineVersion:    return 2;
    case kAsioSupportsTimeInfo: return 1;
    case kAsioResetRequest:
        InterlockedIncrement(&reset_requests);
        InterlockedExchange(&reset_pending, 1);
        return 1;
    case kAsioLatenciesChanged:
    case kAsioResyncRequest:    return 1;
    }
    return 0;
}

static ASIOCallbacks callbacks = { cb_switch, cb_rate, cb_message, cb_switch_ti };

static ASIOError create(IASIO *asio, long size)
{
    ASIOError err;
    int o, h;

    bufinfo[0].isInput = 1; bufinfo[0].channelNum = 0;
    bufinfo[1].isInput = 0; bufinfo[1].channelNum = 0;
    bufinfo[2].isInput = 1; bufinfo[2].channelNum = 1;
    bufinfo[3].isInput = 0; bufinfo[3].channelNum = 1;
    err = asio->lpVtbl->CreateBuffers(asio, bufinfo, 4, size, &callbacks);
    if (err) return err;
    bufsize = size;
    for (o = 0; o < N_OUT; o++)
        for (h = 0; h < 2; h++)
            memcpy(shadow[o][h], bufinfo[out_slot[o]].buffers[h], size * sizeof(float));
    return 0;
}

int main(int argc, char **argv)
{
    IASIO *asio = NULL;
    long nin, nout, bmin, bmax, bpref, bgran, size, recreations = 0;
    const char *mode;
    DWORD t0, waited;
    ASIOError err;
    HRESULT hr;
    BOOL heap_ok;

    if (argc < 3) { fprintf(stderr, "Usage: %s <stop-file> ignore|follow|wrongsize\n", argv[0]); return 2; }
    mode = argv[2];
    setvbuf(stdout, NULL, _IONBF, 0);

    CoInitialize(NULL);
    hr = CoCreateInstance(&CLSID_WineASIO, NULL, CLSCTX_INPROC_SERVER, &IID_IUnknown_L, (void **)&asio);
    if (FAILED(hr) || !asio) { printf("ERROR CoCreateInstance 0x%08lx\n", hr); return 1; }
    if (!asio->lpVtbl->Init(asio, NULL)) { printf("ERROR Init\n"); return 1; }
    asio->lpVtbl->GetChannels(asio, &nin, &nout);
    asio->lpVtbl->GetBufferSize(asio, &bmin, &bmax, &bpref, &bgran);
    printf("INFO mode=%s version=%ld in=%ld out=%ld buf=min%ld/max%ld/pref%ld/gran%ld\n",
           mode, asio->lpVtbl->GetDriverVersion(asio), nin, nout, bmin, bmax, bpref, bgran);
    if (nin < 2 || nout < 2 || bpref < 1 || bpref * 2 > MAX_SIZE) { printf("ERROR channels or size\n"); return 1; }

    size = bpref;
    if (!strcmp(mode, "wrongsize"))
    {
        err = create(asio, bpref * 2);
        printf("CREATE size=%ld (preferred %ld) result=%ld\n", bpref * 2, bpref, err);
        if (!err) size = bpref * 2;
        else if ((err = create(asio, bpref))) { printf("ERROR CreateBuffers %ld\n", err); return 1; }
    }
    else if ((err = create(asio, size))) { printf("ERROR CreateBuffers %ld\n", err); return 1; }

    if ((err = asio->lpVtbl->Start(asio))) { printf("ERROR Start %ld\n", err); return 1; }
    printf("READY size=%ld\n", size);

    t0 = GetTickCount();
    for (waited = 0; GetFileAttributesA(argv[1]) == INVALID_FILE_ATTRIBUTES && waited < 60000; waited += 10)
    {
        Sleep(10);
        if (!InterlockedExchange(&reset_pending, 0)) continue;
        printf("RESET_REQUEST t=%lu size=%ld\n", GetTickCount() - t0, bufsize);
        if (strcmp(mode, "follow")) continue;
        asio->lpVtbl->Stop(asio);
        asio->lpVtbl->DisposeBuffers(asio);
        asio->lpVtbl->GetBufferSize(asio, &bmin, &bmax, &bpref, &bgran);
        err = create(asio, bpref);
        if (!err) err = asio->lpVtbl->Start(asio);
        recreations++;
        printf("RECREATE t=%lu size=%ld result=%ld\n", GetTickCount() - t0, bpref, err);
        if (err) return 1;
    }

    asio->lpVtbl->Stop(asio);
    Sleep(50);
    heap_ok = HeapValidate(GetProcessHeap(), 0, NULL);
    printf("RESULT mode=%s size=%ld cycles=%ld foreign_events=%ld foreign_samples=%ld first_foreign_cycle=%ld "
           "reset_requests=%ld recreations=%ld heap_valid=%d\n",
           mode, bufsize, (long)cycles, (long)foreign_events, (long)foreign_samples,
           (long)first_foreign_cycle, (long)reset_requests, recreations, heap_ok);
    asio->lpVtbl->DisposeBuffers(asio);
    asio->lpVtbl->Release(asio);
    CoUninitialize();
    printf("EXIT\n");
    return 0;
}
