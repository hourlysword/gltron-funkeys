/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The test VM's sound (see make-vm.sh): ALSA's card 0 is a loopback card, on which programs play through FunKey-OS's
 * /etc/asound.conf as they would on the console's codec. This copies what they play, from the loopback's capture
 * side, to the VM's sound card, which QEMU records (run.sh).
 *
 * usage: sndfwd <capture device> <playback device>, e.g. plughw:0,1 plughw:1
 *
 * The loopback card runs both of its sides at the rate of the side that is set up first. So this waits until a
 * program has set up its sound (the loopback's /proc/asound/card0/pcm0p/sub0/hw_params) and then captures at the
 * rate the program chose: the program gets the rate it asks for, as it does from the console's codec (GLtron's mixer
 * asks for 22050 Hz), and QEMU resamples the recording if needed. When the program closes its sound device, this
 * closes its own and waits for the next one.
 *
 * The VM's sound card (virtio-snd) can stop consuming for good after an underrun: the stream stays RUNNING and its
 * position stops moving. Programs playing on it directly then hang in their next write or when they close the device
 * (SDL does both). Here such a stall only stops the copy: after a second without room, the stream is reset.
 *
 * Adapted from my other FunKey S projects.
 */
#include <alsa/asoundlib.h>
#include <stdio.h>
#include <time.h>

#define PLAYBACK_PARAMS "/proc/asound/card0/pcm0p/sub0/hw_params"
#define CHANNELS 2
#define FRAMES 2048
#define CAPTURE_LATENCY_US 200000
#define PLAYBACK_LATENCY_US 500000
#define STALL_MS 1000
#define POLL_MS 20
#define OPEN_ATTEMPTS 5

/* The rate of the loopback's playback side: 0 while no program has it set up */
static unsigned int playback_rate(void)
{
    char line[128];
    unsigned int rate = 0;
    FILE *f = fopen(PLAYBACK_PARAMS, "r");
    if (f == NULL)
        return 0;
    while (fgets(line, sizeof(line), f) != NULL)
        if (sscanf(line, "rate: %u", &rate) == 1)
            break;
    fclose(f);
    return rate;
}

static void sleep_ms(long ms)
{
    struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

static snd_pcm_t *open_pcm(const char *name, snd_pcm_stream_t stream, unsigned int rate, unsigned int latency_us)
{
    snd_pcm_t *pcm;
    int err = snd_pcm_open(&pcm, name, stream, 0);
    if (err < 0) {
        fprintf(stderr, "sndfwd: %s: %s\n", name, snd_strerror(err));
        return NULL;
    }
    err = snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, CHANNELS, rate, 1, latency_us);
    if (err == 0 && stream == SND_PCM_STREAM_CAPTURE) {
        /* snd_pcm_set_params() starts a capture only once a whole buffer is asked for: start it with the first
         * read instead. */
        snd_pcm_sw_params_t *sw;
        snd_pcm_sw_params_alloca(&sw);
        err = snd_pcm_sw_params_current(pcm, sw);
        if (err == 0)
            err = snd_pcm_sw_params_set_start_threshold(pcm, sw, 1);
        if (err == 0)
            err = snd_pcm_sw_params(pcm, sw);
    }
    if (err < 0) {
        fprintf(stderr, "sndfwd: %s at %u Hz: %s\n", name, rate, snd_strerror(err));
        snd_pcm_close(pcm);
        return NULL;
    }
    return pcm;
}

/* After an error (an overrun, an underrun, a stall): reset the stream. 0 to go on, -1 to give up. */
static int recover(snd_pcm_t *pcm, int err, const char *what)
{
    static unsigned long count;

    if (snd_pcm_recover(pcm, err, 1) < 0) {
        snd_pcm_drop(pcm);
        if (snd_pcm_prepare(pcm) < 0) {
            fprintf(stderr, "sndfwd: %s: %s\n", what, snd_strerror(err));
            return -1;
        }
    }
    if (++count % 50 == 1)
        fprintf(stderr, "sndfwd: %lu recover(s) so far, the last one %s: %s\n", count, what, snd_strerror(err));
    return 0;
}

/* Copy until the program's side is closed (or set up again at another rate). 0 then, -1 on a failure. */
static int copy(snd_pcm_t *in, snd_pcm_t *out, unsigned int rate)
{
    static short buf[FRAMES * CHANNELS];
    unsigned long since_check = 0;

    for (;;) {
        snd_pcm_sframes_t n = snd_pcm_readi(in, buf, FRAMES);
        if (n < 0) {
            if (recover(in, (int)n, "reading") < 0)
                return -1;
            continue;
        }
        /* About once a second: is the program still playing? (Once it has stopped, the capture gets silence.) */
        since_check += (unsigned long)n;
        if (since_check >= rate) {
            since_check = 0;
            if (playback_rate() != rate)
                return 0;
        }
        const short *p = buf;
        while (n > 0) {
            snd_pcm_sframes_t w;
            if (snd_pcm_state(out) == SND_PCM_STATE_RUNNING && snd_pcm_wait(out, STALL_MS) == 0)
                w = -ETIMEDOUT;
            else
                w = snd_pcm_writei(out, p, (snd_pcm_uframes_t)n);
            if (w < 0) {
                if (recover(out, (int)w, "writing") < 0)
                    return -1;
                continue;
            }
            p += w * CHANNELS;
            n -= w;
        }
    }
}

int main(int argc, char **argv)
{
    int failures = 0;

    if (argc != 3) {
        fprintf(stderr, "usage: sndfwd <capture device> <playback device>\n");
        return 2;
    }
    fprintf(stderr, "sndfwd: waiting for a program to play\n");
    for (;;) {
        unsigned int rate;
        snd_pcm_t *in, *out = NULL;
        int result;

        while ((rate = playback_rate()) == 0)
            sleep_ms(POLL_MS);
        in = open_pcm(argv[1], SND_PCM_STREAM_CAPTURE, rate, CAPTURE_LATENCY_US);
        if (in != NULL)
            out = open_pcm(argv[2], SND_PCM_STREAM_PLAYBACK, rate, PLAYBACK_LATENCY_US);
        if (in == NULL || out == NULL) {
            if (in != NULL)
                snd_pcm_close(in);
            if (++failures >= OPEN_ATTEMPTS)
                return 1;
            sleep_ms(1000);
            continue;
        }
        failures = 0;
        fprintf(stderr, "sndfwd: %s -> %s, %u Hz (the program's rate)\n", argv[1], argv[2], rate);
        result = copy(in, out, rate);
        /* Closed at once, not drained: a stalled sound card would never drain. */
        snd_pcm_close(in);
        snd_pcm_close(out);
        if (result < 0)
            return 1;
        fprintf(stderr, "sndfwd: the program has stopped playing\n");
    }
}
