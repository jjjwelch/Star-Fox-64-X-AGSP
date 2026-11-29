/* aica_mixer_arm.c -- the AICA's 64 channels, in software, into one
 * ALSA stream.
 *
 * Each channel plays what its registers say, as KallistiOS's aica.c wrote
 * them (aica_fw_xbox.c):
 *
 *   reg 0x00  KYONB (key on, handled at the KYONEX write), LPCTL (loop),
 *             PCMS (0 PCM16, 1 PCM8, 2 ADPCM, 3 ADPCM long stream)
 *   reg 0x08  LSA, reg 0x0C LEA -- loop start / end, in samples
 *   reg 0x18  OCT (bits 11-14, signed) and FNS (bits 0-9): the channel plays
 *             2^OCT * (1 + FNS/1024) samples per 44.1 kHz output sample
 *   reg 0x24  DIPAN (bits 0-4) and DISDL (bits 8-11, 3 dB a step, 0 = off)
 *   reg 0x28  TL (bits 8-15): attenuation, 16 steps to 6 dB
 *
 * The decoder is the AICA's Yamaha ADPCM (aica_decode.h; the port's encoder,
 * tools/aica/yamaha_adpcm.py, models the same chip): a nibble moves the
 * prediction by (2m + 1) * scale / 8 and the scale by {230 x4, 307, 409, 512,
 * 614} / 256, clamped to 127..24576. Between samples the channel is linearly
 * interpolated.
 *
 * KOS's stock driver never routes a channel into the DSP (it leaves IMXL and
 * the effect outputs at 0, aica_init), so there is no DSP to run: the
 * direct outputs are the whole mix, scaled by the master volume (MVOL,
 * 0x2800).
 *
 * Every 100 samples the clock word gains its 10 ticks of 4410 Hz and the
 * firmware takes a pass (aica_fw_pass), so its commands land and its
 * channels change on the boundaries they do on the Dreamcast. */
#include "xbox_xtl.h"

#include <string.h>
#include <stdio.h>

#include <kos/dbglog.h>
#include "aica_cmd_iface.h"
#include "aica/aica_xbox.h"

#include "aica/aica_decode.h"
#include "xbox_settings.h"

static Voice sV[64];
static CRITICAL_SECTION sLock;  /* key on/off from the firmware vs the mix */
static int sLockReady;

/* ==================================================== key on / key off */

void aica_mixer_key_on(int ch)
{
    Voice *v = &sV[ch];
    volatile unsigned char *r = xbox_aica_regs + 0x80 * ch;
    uint32_t r0;

    if (v->keyed)
        return;                 /* already on: KYONEX does not restart it */
    if (sLockReady)
        EnterCriticalSection(&sLock);
    r0 = *(volatile uint32_t *)r;
    v->fmt = (int)((r0 >> 7) & 3);
    v->loop = (r0 & 0x0200) != 0;
    v->lsa = *(volatile uint32_t *)(r + 8) & 0xFFFF;
    v->lea = *(volatile uint32_t *)(r + 12) & 0xFFFF;
    v->data = (const uint8_t *)aica_host(xbox_aica_chan_base[ch]);
    v->pos = 0;
    v->frac = 0;
    v->dec = 0;
    v->pred = 0;
    v->scale = 127;
    v->loop_saved = 0;
    v->keyed = 1;
    v->playing = (v->lea > 0 && v->data != NULL);
    if (v->playing)
    {
        v->cur = decode_next(v);
        v->nxt = (v->lea > 1 || v->loop) ? decode_next(v) : 0;
    }
    if (sLockReady)
        LeaveCriticalSection(&sLock);
}

void aica_mixer_key_off(int ch)
{
    sV[ch].keyed = 0;
    sV[ch].playing = 0;
}

uint32_t aica_mixer_pos(int ch)
{
    return sV[ch].pos;
}

/* ============================================================ levels */

/* 2^(-n/16): TL, 16 steps a halving */
static float sTlGain[256];
/* DISDL / IMXL / EFSDL / MVOL: 15 = 0 dB, 3 dB a step, 0 = off */
static float sLevelGain[16];
/* DIPAN's attenuation of the far side: 3 dB a step, 15 = off */
static float sPanGain[16];

/* Built by multiplication, not pow(): libm's pow drags libcpp's unwinder
 * into the link, and that wants __eh_frame bounds this XBE does not have
 * (the OoT-X port met the same thing with log10). 2^(-1/16) and 2^(-1/2)
 * to double precision; the powers are exact to float. */
static void tables_init(void)
{
    const double r16 = 0.95760328069857364693630563514;    /* 2^(-1/16) */
    const double r2 = 0.70710678118654752440084436210;     /* 2^(-1/2) */
    double g;
    int i;

    for (i = 0, g = 1.0; i < 256; i++, g *= r16)
        sTlGain[i] = (float)g;
    sLevelGain[0] = 0.0f;
    for (i = 15, g = 1.0; i >= 1; i--, g *= r2)
        sLevelGain[i] = (float)g;
    for (i = 0, g = 1.0; i < 15; i++, g *= r2)
        sPanGain[i] = (float)g;
    sPanGain[15] = 0.0f;
}

/* =========================================================== the mix */

/* The last TAP_FRAMES frames mixed, for the sound test's spectrum analyzer
 * (aica_mixer_tap). The N64 game reads its own output buffer for it; the
 * Dreamcast's mix never passes through the CPU, so the port gives it none. */
#define TAP_FRAMES 1024
static int16_t sTap[TAP_FRAMES * 2];
static volatile unsigned sTapHead;      /* frames written, ever */

static void tap_append(const int16_t *out, int n)
{
    unsigned h = sTapHead;
    int i;

    for (i = 0; i < n; i++, h++)
    {
        sTap[(h & (TAP_FRAMES - 1)) * 2] = out[2 * i];
        sTap[(h & (TAP_FRAMES - 1)) * 2 + 1] = out[2 * i + 1];
    }
    sTapHead = h;
}

/* `n` stereo samples into out[]. */
static void mix(int16_t *out, int n)
{
    float accL[AICA_PASS], accR[AICA_PASS];
    int ch, i;
    /* the AICA's master level, and the port menu's master volume */
    float mvol = sLevelGain[xbox_aica_regs[0x2800] & 0x0F] * ((float) gXboxCfg.masterVolume * 0.01f);

    memset(accL, 0, sizeof(float) * n);
    memset(accR, 0, sizeof(float) * n);

    EnterCriticalSection(&sLock);
    for (ch = 0; ch < 64; ch++)
    {
        Voice *v = &sV[ch];
        volatile unsigned char *r = xbox_aica_regs + 0x80 * ch;
        uint32_t pitch, step, r24;
        int oct, dipan;
        float tl, gL, gR;

        if (!v->playing)
            continue;
        r24 = *(volatile uint32_t *)(r + 0x24);
        pitch = *(volatile uint32_t *)(r + 0x18);
        oct = (int)((pitch >> 11) & 0xF);
        if (oct & 8)
            oct -= 16;
        step = (1024u + (pitch & 0x3FF));       /* x 2^oct / 1024, in 16.16 */
        step = (oct >= -6) ? step << (oct + 6) : step >> (-oct - 6);
        tl = sTlGain[r[0x29]];
        dipan = (int)(r24 & 0x1F);
        gL = gR = tl * sLevelGain[(r24 >> 8) & 0x0F];
        if (dipan & 0x10)
            gR *= sPanGain[dipan & 0x0F];       /* to the left */
        else
            gL *= sPanGain[dipan & 0x0F];       /* to the right */

        for (i = 0; i < n && v->playing; i++)
        {
            float s = (float)v->cur + (float)(v->nxt - v->cur) * ((float)v->frac * (1.0f / 65536.0f));

            accL[i] += s * gL;
            accR[i] += s * gR;
            v->frac += step;
            while (v->frac >= 65536u)
            {
                v->frac -= 65536u;
                v->pos++;
                if (v->pos >= v->lea)
                {
                    if (!v->loop)
                    {
                        /* a one-shot ends at LEA; the slot stays keyed on */
                        v->playing = 0;
                        break;
                    }
                    v->pos = v->lsa;
                }
                v->cur = v->nxt;
                v->nxt = (v->loop || v->dec < v->lea) ? decode_next(v) : 0;
            }
        }
    }
    LeaveCriticalSection(&sLock);

    for (i = 0; i < n; i++)
    {
        float l = accL[i] * mvol;
        float rr = accR[i] * mvol;
        int il = (int)l, ir = (int)rr;

        out[2 * i] = (int16_t)(il > 32767 ? 32767 : il < -32768 ? -32768 : il);
        out[2 * i + 1] = (int16_t)(ir > 32767 ? 32767 : ir < -32768 ? -32768 : ir);
    }
    tap_append(out, n);
}

/* `frames` stereo frames of the latest mix, resampled from 44.1 kHz to
 * `rate` (linear), interleaved into dst. Read on the game's audio thread
 * while the mixer writes: a frame torn by the race only moves a bar. */
void aica_mixer_tap(int16_t *dst, int frames, int rate)
{
    unsigned head = sTapHead;
    double step = (double)AICA_RATE / (double)(rate > 0 ? rate : AICA_RATE);
    double pos = (double)head - 1.0 - step * (double)(frames - 1);
    int i;

    for (i = 0; i < frames; i++, pos += step)
    {
        unsigned a = (unsigned)pos;
        float f = (float)(pos - (double)a);
        const int16_t *s0 = &sTap[(a & (TAP_FRAMES - 1)) * 2];
        const int16_t *s1 = &sTap[((a + 1) & (TAP_FRAMES - 1)) * 2];

        dst[2 * i] = (int16_t)((float)s0[0] + ((float)s1[0] - (float)s0[0]) * f);
        dst[2 * i + 1] = (int16_t)((float)s0[1] + ((float)s1[1] - (float)s0[1]) * f);
    }
}

/* ====================================================== the stream
 * ALSA, opened by dlopen (the console has libasound.so.2): "default" first,
 * then "plughw:0,0". A thread makes PACKET_PASSES firmware passes and mixes,
 * and writes the result; the blocking write is the clock. If no device
 * opens, the same passes run on a timer and the mix is thrown away (the game
 * waits on the firmware's status block and its sequencer is the music's
 * clock). */
#include <dlfcn.h>
#include <time.h>
#include "arm.h"

#define PACKET_PASSES  4                    /* 400 samples, 9 ms */
#define PACKET_SAMPLES (AICA_PASS * PACKET_PASSES)

typedef struct snd_pcm snd_pcm_t;
static int (*p_open)(snd_pcm_t **, const char *, int, int);
static int (*p_set_params)(snd_pcm_t *, int fmt, int access, unsigned ch, unsigned rate, int resample, unsigned latency);
static long (*p_writei)(snd_pcm_t *, const void *, unsigned long);
static int (*p_recover)(snd_pcm_t *, int err, int silent);
static int (*p_close)(snd_pcm_t *);
static int (*p_prepare)(snd_pcm_t *);

static snd_pcm_t *sPcm;
static int16_t sPacket[PACKET_SAMPLES * 2];
static int sStarted;
static int sAudioOn;
static int sOpenFails;

static void fill_packet(int16_t *dst)
{
    int p;

    for (p = 0; p < PACKET_PASSES; p++)
    {
        /* the clock word: 10 ticks of 4410 Hz per 100 samples */
        volatile uint32_t *clock = (volatile uint32_t *)aica_host(AICA_MEM_CLOCK);

        *clock += 10;
        aica_fw_pass();
        mix(dst + p * AICA_PASS * 2, AICA_PASS);
    }
}

static int alsa_open(unsigned latency_us)
{
    static const char *names[] = { "default", "plughw:0,0", "hw:0,0" };
    void *lib = dlopen("libasound.so.2", RTLD_NOW);
    int i;
    char line[160];

    if (lib == NULL)
        lib = dlopen("libasound.so", RTLD_NOW);
    if (lib == NULL)
        return -1;
    *(void **)&p_open = dlsym(lib, "snd_pcm_open");
    *(void **)&p_set_params = dlsym(lib, "snd_pcm_set_params");
    *(void **)&p_writei = dlsym(lib, "snd_pcm_writei");
    *(void **)&p_recover = dlsym(lib, "snd_pcm_recover");
    *(void **)&p_close = dlsym(lib, "snd_pcm_close");
    *(void **)&p_prepare = dlsym(lib, "snd_pcm_prepare");
    if (!p_open || !p_set_params || !p_writei || !p_recover)
        return -1;
    for (i = 0; i < 3; i++)
    {
        snd_pcm_t *h = NULL;

        /* SND_PCM_STREAM_PLAYBACK 0, mode 0; format S16_LE 2, access RW_INTERLEAVED 3 */
        if (p_open(&h, names[i], 0, 0) < 0 || h == NULL)
        {
            if (sOpenFails < 3)
            {
                snprintf(line, sizeof(line), "audio: cannot open \"%s\"\n", names[i]);
                arm_log_write(line);
            }
            sOpenFails++;
            continue;
        }
        if (p_set_params(h, 2, 3, 2, AICA_RATE, 1, latency_us) < 0)
        {
            snprintf(line, sizeof(line), "audio: \"%s\" refused %d Hz stereo\n", names[i], AICA_RATE);
            arm_log_write(line);
            if (p_close)
                p_close(h);
            continue;
        }
        sPcm = h;
        snprintf(line, sizeof(line), "audio: opened \"%s\" at %d Hz\n", names[i], AICA_RATE);
        arm_log_write(line);
        return 0;
    }
    return -1;
}

void xbox_fpu_setup(void);

static unsigned sLatency;

/* The one audio thread: while no device is open (the frontend that
 * launched the game can still hold it for a moment) the passes run on a
 * timer, the mix is thrown away, and the device is tried again every second;
 * once it opens, the blocking write is the clock. */
static DWORD WINAPI mixer_thread(LPVOID arg)
{
    static int16_t scratch[AICA_PASS * 2];
    uint64_t next = 0, retry = 0;
    LARGE_INTEGER f, t;
    int tries = 0;

    (void)arg;
    xbox_fpu_setup();
    QueryPerformanceFrequency(&f);
    for (;;)
    {
        if (sPcm == NULL)
        {
            volatile uint32_t *clock = (volatile uint32_t *)aica_host(AICA_MEM_CLOCK);

            QueryPerformanceCounter(&t);
            if (next == 0)
                next = (uint64_t)t.QuadPart;
            if ((uint64_t)t.QuadPart >= retry && tries < 120)
            {
                retry = (uint64_t)t.QuadPart + (uint64_t)f.QuadPart;
                tries++;
                if (alsa_open(sLatency) == 0)
                {
                    next = 0;
                    continue;
                }
            }
            if ((uint64_t)t.QuadPart < next)
            {
                Sleep(1);
                continue;
            }
            next += (uint64_t)f.QuadPart * AICA_PASS / AICA_RATE;
            *clock += 10;
            aica_fw_pass();
            mix(scratch, AICA_PASS);
        }
        else
        {
            long r;

            fill_packet(sPacket);
            r = p_writei(sPcm, sPacket, PACKET_SAMPLES);
            if (r < 0)
                p_recover(sPcm, (int)r, 1);
            else if (r < PACKET_SAMPLES)
            {
                long r2 = p_writei(sPcm, sPacket + r * 2, PACKET_SAMPLES - r);

                if (r2 < 0)
                    p_recover(sPcm, (int)r2, 1);
            }
        }
    }
    return 0;
}

int aica_mixer_start(void)
{
    HANDLE th;

    if (sStarted)
        return 0;
    sStarted = 1;
    if (!sLockReady)
    {
        InitializeCriticalSection(&sLock);
        sLockReady = 1;
    }
    tables_init();
    sLatency = (unsigned)arm_cfg_int("audiolatency", 120000);
    memset(sPacket, 0, sizeof(sPacket));
    th = CreateThread(NULL, 256 * 1024, mixer_thread, NULL, 0, NULL);
    if (th == NULL)
        return -1;
    SetThreadPriority(th, THREAD_PRIORITY_TIME_CRITICAL);
    CloseHandle(th);
    arm_log_write("aica: software AICA up -- 64 channels, 44100 Hz\n");
    return 0;
}
