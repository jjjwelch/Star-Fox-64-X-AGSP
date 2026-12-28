/* aica_mixer_arm.c -- the music's, the effects' and the radio's 64 voices, mixed for ALSA.
 *
 * A voice plays what its channel's settings say, as the port's sound code (aica_fw_xbox.c, src/audio/aica_synth.c) wrote them:
 *   0x00  loop, format (0 16-bit, 1 8-bit, 2/3 ADPCM)       0x08, 0x0C  loop start, end, in samples
 *   0x18  pitch: 2^OCT * (1 + FNS/1024) samples per 44.1 kHz output sample
 *   0x24  pan and level (3 dB a step)                       0x28  attenuation, 16 steps to 6 dB
 * The sound is made a hundred samples at a time, with NEON: a voice's samples are decoded for the whole hundred (ADPCM: aica_decode.h), then read
 * at its pitch, then added in. The samples that come out are the ones the chip's emulation made, to the last bit (tools/arm/test/mixtest.c holds
 * one against the other).
 *
 * Every hundred samples the clock word gains its 10 ticks of 4410 Hz and the sound code takes a pass (aica_fw_pass): its commands land and its voices
 * change where they do on the Dreamcast. */
#define _GNU_SOURCE
#include "xbox_xtl.h"

#include <arm_neon.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <kos/dbglog.h>
#include "aica_cmd_iface.h"
#include "aica/aica_xbox.h"

#include "aica/aica_decode.h"
#include "xbox_settings.h"
#include "arm.h"

static Voice sV[64];
static volatile uint32_t sPlayed[64], sKeys[64];        /* samples a voice has gone through since its key on, and how many of those it has had */
static pthread_mutex_t sLock;  /* key on/off from the firmware vs the mix */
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
        pthread_mutex_lock(&sLock);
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
    sPlayed[ch] = 0;
    sKeys[ch]++;
    v->playing = (v->lea > 0 && v->data != NULL);
    if (v->playing)
    {
        v->cur = decode_next(v);
        v->nxt = (v->lea > 1 || v->loop) ? decode_next(v) : 0;
    }
    if (sLockReady)
        pthread_mutex_unlock(&sLock);
}

void aica_mixer_key_off(int ch)
{
    sV[ch].keyed = 0;
    sV[ch].playing = 0;
}

/* how far a voice has played, for what is written into sound RAM as it goes (src/audio/aica_synth.c's long samples): the mix is made in bursts, when the
 * sound device has room for one, so the clock doesn't say */
uint32_t aica_mixer_played(int ch) { return sPlayed[ch]; }
uint32_t aica_mixer_keys(int ch) { return sKeys[ch]; }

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

/* what a voice gives the next n outputs, before its levels, and how many of them it still sounds in */
static int voice_run(Voice *v, uint32_t step, float *s, int n)
{
    static int16_t src[AICA_PASS * 256 + 8];    /* (under 2^8 samples an output) */
    static uint16_t at[AICA_PASS + 8], fr[AICA_PASS + 8];
    uint32_t pos = v->frac, adv;
    int i, k, m;

    /* a one-shot that ends within the pass gives the samples before it */
    if (!v->loop)
    {
        const uint32_t left = v->lea > v->pos ? v->lea - v->pos : 0;    /* source samples until the end */

        if (((uint64_t)v->frac + (uint64_t)step * (uint32_t)n) >> 16 >= left)
        {
            const uint64_t t = ((uint64_t)left << 16) - v->frac;        /* the first output step that crosses it is its last */
            const int last = step ? (int)((t + step - 1) / step) : n;

            if (last < n) n = last;
            m = 1;
        }
        else m = 0;
    }
    else m = 0;
    for (i = 0; i < n; i++) { at[i] = (uint16_t)(pos >> 16); fr[i] = (uint16_t)pos; pos += step; }
    adv = pos >> 16;
    src[0] = (int16_t)v->cur;
    src[1] = (int16_t)v->nxt;
    if (m)                              /* ended: nothing after matters but that it is silent */
    {
        for (k = 2; k <= (int)adv + 1 && v->dec < v->lea; k++) src[k] = (int16_t)decode_next(v);
        for (; k <= (int)adv + 1; k++) src[k] = 0;
        v->playing = 0;
        v->pos = v->lea;
        v->frac = pos & 0xFFFF;
    }
    else
    {
        for (k = 2; k <= (int)adv + 1; k++) src[k] = (v->loop || v->dec < v->lea) ? (int16_t)decode_next(v) : 0;
        v->cur = src[adv];
        v->nxt = src[adv + 1];
        v->frac = pos & 0xFFFF;
        v->pos += adv;
        if (v->loop && v->pos >= v->lea)
        {
            const uint32_t len = v->lea > v->lsa ? v->lea - v->lsa : 1;

            v->pos = v->lsa + (v->pos - v->lea) % len;
        }
    }
    for (i = n; i & 3; i++) { at[i] = 0; fr[i] = 0; }
    for (i = 0; i < n; i += 4)
    {
        int16x4x2_t p = { { vdup_n_s16(0), vdup_n_s16(0) } };
        int32x4_t c;
        float32x4_t d;

        p = vld2_lane_s16(&src[at[i]], p, 0);
        p = vld2_lane_s16(&src[at[i + 1]], p, 1);
        p = vld2_lane_s16(&src[at[i + 2]], p, 2);
        p = vld2_lane_s16(&src[at[i + 3]], p, 3);
        c = vmovl_s16(p.val[0]);
        d = vmulq_f32(vcvtq_f32_s32(vsubl_s16(p.val[1], p.val[0])), vmulq_n_f32(vcvtq_f32_u32(vmovl_u16(vld1_u16(&fr[i]))), 1.0f / 65536.0f));
        vst1q_f32(&s[i], vaddq_f32(vcvtq_f32_s32(c), d));
    }
    for (i = n; i & 3; i++) s[i] = 0.0f;
    return n;
}

static inline void add_in(float *acc, const float *s, float g, int n)
{
    int i;

    for (i = 0; i < n; i += 4) vst1q_f32(&acc[i], vaddq_f32(vld1q_f32(&acc[i]), vmulq_n_f32(vld1q_f32(&s[i]), g)));
}

/* AICA_PASS stereo samples into out[]. */
static void mix(int16_t *out)
{
    static float accL[AICA_PASS], accR[AICA_PASS], s[AICA_PASS + 4];
    const int n = AICA_PASS;
    /* the AICA's master level, and the port menu's master volume */
    const float mvol = sLevelGain[xbox_aica_regs[0x2800] & 0x0F] * ((float) gXboxCfg.masterVolume * 0.01f);
    int ch, i;

    memset(accL, 0, sizeof(accL));
    memset(accR, 0, sizeof(accR));
    pthread_mutex_lock(&sLock);
    for (ch = 0; ch < 64; ch++)
    {
        Voice *v = &sV[ch];
        volatile unsigned char *r = xbox_aica_regs + 0x80 * ch;
        uint32_t pitch, step, r24;
        int oct, dipan, k;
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
        {
            const uint32_t was = v->frac;

            k = voice_run(v, step, s, n);
            sPlayed[ch] += (uint32_t)((was + (uint64_t)step * (uint32_t)k) >> 16);
        }
        if (gL != 0.0f) add_in(accL, s, gL, k);
        if (gR != 0.0f) add_in(accR, s, gR, k);
    }
    pthread_mutex_unlock(&sLock);
    for (i = 0; i < n; i += 4)
    {
        int16x4x2_t o;

        o.val[0] = vqmovn_s32(vcvtq_s32_f32(vmulq_n_f32(vld1q_f32(&accL[i]), mvol)));
        o.val[1] = vqmovn_s32(vcvtq_s32_f32(vmulq_n_f32(vld1q_f32(&accR[i]), mvol)));
        vst2_s16(&out[2 * i], o);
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
 * The mix is made in packets of PACKET_PASSES firmware passes (9 ms at 44.1 kHz) by a thread of its own, and written to
 * ALSA, whose blocking write is the thread's pace. The device is opened at 48 kHz (sf64.ini audiorate) and the mix
 * upsampled linearly: the sound system's own resampler costs more than this does. */

#define PACKET_PASSES  4                    /* 400 samples, 9 ms */
#define PACKET_SAMPLES (AICA_PASS * PACKET_PASSES)

typedef struct snd_pcm snd_pcm_t;
static int (*p_open)(snd_pcm_t **, const char *, int, int);
static int (*p_set_params)(snd_pcm_t *, int fmt, int access, unsigned ch, unsigned rate, int resample, unsigned latency);
static long (*p_writei)(snd_pcm_t *, const void *, unsigned long);
static int (*p_recover)(snd_pcm_t *, int err, int silent);
static snd_pcm_t *sPcm;
void xbox_fpu_setup(void);
static uint64_t now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static int sDevRate = 48000;
static unsigned sLatencyUs = 120000;
static int sStarted;

static int pcm_open(void)
{
    /* sf64.ini audiodev: 0 = "default" first (the sound system's dmix), 1 = "plughw:0,0" first, 2 = "hw:0,0" first */
    static const char *const orders[3][3] = { { "default", "plughw:0,0", "hw:0,0" },
                                              { "plughw:0,0", "default", "hw:0,0" },
                                              { "hw:0,0", "plughw:0,0", "default" } };
    int dev = arm_cfg_int("audiodev", 0), i;
    static void *lib;

    if (dev < 0 || dev > 2)
        dev = 0;
    if (!lib)
    {
        lib = dlopen("libasound.so.2", RTLD_NOW);
        if (!lib)
            lib = dlopen("libasound.so", RTLD_NOW);
        if (!lib)
        {
            static int told;

            if (!told++)
                arm_log("audio: libasound not found\n");
            return -1;
        }
        *(void **)&p_open = dlsym(lib, "snd_pcm_open");
        *(void **)&p_set_params = dlsym(lib, "snd_pcm_set_params");
        *(void **)&p_writei = dlsym(lib, "snd_pcm_writei");
        *(void **)&p_recover = dlsym(lib, "snd_pcm_recover");
    }
    if (!p_open || !p_set_params || !p_writei || !p_recover)
        return -1;
    for (i = 0; i < 3; i++)
    {
        snd_pcm_t *h = NULL;
        static short silence[1600 * 2];
        int n;

        if (p_open(&h, orders[dev][i], 0, 0) < 0 || h == NULL)
        {
            arm_log("audio: cannot open \"%s\"\n", orders[dev][i]);
            continue;
        }
        /* S16_LE 2, RW_INTERLEAVED 3 */
        if (p_set_params(h, 2, 3, 2, (unsigned)sDevRate, 1, sLatencyUs) < 0)
        {
            arm_log("audio: \"%s\" refused %d Hz stereo\n", orders[dev][i], sDevRate);
            continue;
        }
        sPcm = h;
        for (n = 0; n < 3 && p_writei(sPcm, silence, 1600) > 0; n++)
            ;
        arm_log("audio: opened \"%s\" at %d Hz (the mix is %d Hz)\n", orders[dev][i], sDevRate, AICA_RATE);
        return 0;
    }
    return -1;
}

static int16_t sPcmBuf[PACKET_SAMPLES * 2];

static void fill_packet(void)
{
    int p;

    for (p = 0; p < PACKET_PASSES; p++)
    {
        /* the clock word: 10 ticks of 4410 Hz per 100 samples */
        volatile uint32_t *clock = (volatile uint32_t *)aica_host(AICA_MEM_CLOCK);

        *clock += 10;
        aica_fw_pass();
        mix(sPcmBuf + p * AICA_PASS * 2);
    }
}

/* linear upsampling from the mix's rate to the device's */
static long upsample(const int16_t *in, long frames, int16_t *out, long cap)
{
    static double phase;
    static int16_t prev[2];
    const double step = (double)AICA_RATE / sDevRate;
    long n = 0, i = 0;

    while (i < frames && n < cap)
    {
        const int16_t *a = i == 0 ? prev : in + (i - 1) * 2;
        const int16_t *b = in + i * 2;
        float t = (float)phase;

        out[n * 2] = (int16_t)(a[0] + (b[0] - a[0]) * t);
        out[n * 2 + 1] = (int16_t)(a[1] + (b[1] - a[1]) * t);
        n++;
        phase += step;
        if (phase >= 1.0)
        {
            phase -= 1.0;
            i++;
        }
    }
    prev[0] = in[(frames - 1) * 2];
    prev[1] = in[(frames - 1) * 2 + 1];
    return n;
}

static void *mixer_thread(void *arg)
{
    static int16_t up[PACKET_SAMPLES * 2 * 2 + 64];
    uint64_t nextTry = 0;
    int boost = arm_cfg_int("audioprio", -10);

    (void)arg;
    xbox_fpu_setup();
    if (boost)
        setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), boost);
    for (;;)
    {
        long n, r;
        const int16_t *buf = sPcmBuf;

        fill_packet();
        if (!sPcm)
        {
            /* no device (yet): the firmware still has to run, and keep its time */
            struct timespec ts = { 0, (long)(PACKET_SAMPLES * 1000000000ll / AICA_RATE) };
            uint64_t now = now_ms();

            if (now >= nextTry)
            {
                nextTry = now + 1000;
                pcm_open();
            }
            if (!sPcm)
            {
                nanosleep(&ts, NULL);
                continue;
            }
        }
        if (sDevRate != AICA_RATE)
        {
            n = upsample(sPcmBuf, PACKET_SAMPLES, up, (long)(sizeof(up) / 4));
            buf = up;
        }
        else
            n = PACKET_SAMPLES;
        r = p_writei(sPcm, buf, (unsigned long)n);
        if (r < 0)
        {
            p_recover(sPcm, (int)r, 1);
            r = p_writei(sPcm, buf, (unsigned long)n);
            if (r < 0)
                p_recover(sPcm, (int)r, 1);
        }
    }
    return NULL;
}

int aica_mixer_start(void)
{
    pthread_t th;
    pthread_mutexattr_t a;
    int k;

    if (sStarted)
        return 0;
    sStarted = 1;
    if (!sLockReady)
    {
        pthread_mutexattr_init(&a);
        pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
        pthread_mutex_init(&sLock, &a);
        sLockReady = 1;
    }
    tables_init();
    sDevRate = arm_cfg_int("audiorate", 48000);
    if (sDevRate < AICA_RATE)
        sDevRate = AICA_RATE;
    sLatencyUs = (unsigned)arm_cfg_int("audiolatency", 120000);
    for (k = 0; k < 3 && pcm_open() != 0; k++)
        usleep(200000);
    if (!sPcm)
        arm_log("audio: no ALSA device, trying again while the game runs\n");
    /* the first packets before the thread starts, so the game's first look at the firmware's status finds it up */
    if (pthread_create(&th, NULL, mixer_thread, NULL) != 0)
    {
        arm_log("audio: cannot start the mixer thread\n");
        return -1;
    }
    pthread_detach(th);
    return 0;
}
