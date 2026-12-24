/* jack_bufsize_ctl.c - native JACK client for run.sh: records out_1 of the ASIO
 * driver under test, changes the buffer size of the JACK server between the
 * phases, and reports per phase whether the sawtooth of asio_bufsize.c arrived
 * unbroken.
 *
 * Usage: jack_bufsize_ctl <ms> [<frames> <ms>]...
 *   Waits for an output port "<client>:out_1" of another client, connects it to
 *   its input, records for <ms>, then for every further pair sets the server's
 *   buffer size to <frames> and records for <ms>. A phase begins right before
 *   its buffer size change, so it contains the transition.
 *
 * Per sample: silent (exactly 0), signal that continues the sawtooth, or a
 * discontinuity (two samples of signal that do not follow each other). "starts"
 * and "stops" count the changes between silence and signal.
 *
 * It changes the buffer size of the server it is connected to: run it against a
 * separate server (JACK_DEFAULT_SERVER), never a working one. No server is started.
 * Build: gcc -O2 -Wall -o jack_bufsize_ctl jack_bufsize_ctl.c -ljack -lm */

#include <jack/jack.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SAW_PERIOD 480
#define MAX_PHASES 16

struct stats { long samples, signal, silent, disc, starts, stops, nmin, nmax, calls; };

static jack_client_t *client;
static jack_port_t *in_port;
static struct stats stats[MAX_PHASES];
static volatile int phase = -1;     /* -1: not recording */
static float prev;

static int process(jack_nframes_t nframes, void *arg)
{
    const float *in = jack_port_get_buffer(in_port, nframes);
    const float step = 0.5f / SAW_PERIOD;
    int p = phase;
    struct stats *s;
    jack_nframes_t i;

    (void)arg;
    if (p < 0) { prev = nframes ? in[nframes - 1] : prev; return 0; }
    s = &stats[p];
    s->calls++;
    if (!s->nmin || (long)nframes < s->nmin) s->nmin = nframes;
    if ((long)nframes > s->nmax) s->nmax = nframes;
    for (i = 0; i < nframes; i++)
    {
        float cur = in[i], d = cur - prev;

        s->samples++;
        if (cur == 0.0f)
        {
            s->silent++;
            if (prev != 0.0f) s->stops++;
        }
        else
        {
            s->signal++;
            if (prev == 0.0f) s->starts++;
            else if (fabsf(d - step) > 1e-4f && fabsf(d - (step - 0.5f)) > 1e-4f) s->disc++;
        }
        prev = cur;
    }
    return 0;
}

/* The out_1 port of another client that is not a physical port. */
static const char *find_source(void)
{
    static char name[512];
    const char **ports = jack_get_ports(client, ":out_1$", JACK_DEFAULT_AUDIO_TYPE, JackPortIsOutput);
    const char *found = NULL;
    int i;

    for (i = 0; ports && ports[i]; i++)
    {
        jack_port_t *p = jack_port_by_name(client, ports[i]);
        if (!p || jack_port_is_mine(client, p) || (jack_port_flags(p) & JackPortIsPhysical)) continue;
        snprintf(name, sizeof(name), "%s", ports[i]);
        found = name;
        break;
    }
    jack_free(ports);
    return found;
}

static void report(int p)
{
    struct stats *s = &stats[p];
    printf("PHASE %d period=%u samples=%ld signal=%ld silent=%ld discontinuities=%ld starts=%ld stops=%ld "
           "nframes=%ld..%ld\n", p, jack_get_buffer_size(client), s->samples, s->signal, s->silent,
           s->disc, s->starts, s->stops, s->nmin, s->nmax);
}

int main(int argc, char **argv)
{
    const char *src = NULL;
    int i, p = 0;

    if (argc < 2 || argc % 2 || argc / 2 > MAX_PHASES)
    {
        fprintf(stderr, "Usage: %s <ms> [<frames> <ms>]...\n", argv[0]);
        return 2;
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    if (!(client = jack_client_open("bs-ctl", JackNoStartServer, NULL)))
    {
        printf("ERROR no JACK server\n");
        return 1;
    }
    in_port = jack_port_register(client, "in", JACK_DEFAULT_AUDIO_TYPE, JackPortIsInput, 0);
    jack_set_process_callback(client, process, NULL);
    if (!in_port || jack_activate(client)) { printf("ERROR activate\n"); return 1; }

    for (i = 0; i < 300 && !(src = find_source()); i++) usleep(100000);
    if (!src) { printf("ERROR no out_1 port of a driver appeared\n"); jack_client_close(client); return 1; }
    if (jack_connect(client, src, jack_port_name(in_port)))
    {
        printf("ERROR connect %s\n", src);
        jack_client_close(client);
        return 1;
    }
    printf("wired: %s -> %s, period %u\n", src, jack_port_name(in_port), jack_get_buffer_size(client));
    usleep(500000);

    phase = p;
    usleep(atoi(argv[1]) * 1000);
    report(p);
    for (i = 2; i + 1 < argc; i += 2)
    {
        phase = ++p;
        if (jack_set_buffer_size(client, atoi(argv[i])))
            printf("ERROR jack_set_buffer_size %s\n", argv[i]);
        usleep(atoi(argv[i + 1]) * 1000);
        report(p);
    }
    phase = -1;
    jack_client_close(client);
    return 0;
}
