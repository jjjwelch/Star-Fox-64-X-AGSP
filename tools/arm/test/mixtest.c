/* mixtest.c -- the mixer (Platform/arm/aica_mixer_arm.c) against the one it came from, which made every sample by itself (OLD: that file as of
 * commit 58a993e): random notes, pitches, levels, loops and formats, every sample compared. For qemu-arm:
 *   zig cc <build.py's flags> -DOLD='"old.c"' mixtest.c -o mixtest && qemu-arm mixtest */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <time.h>
#define aica_mixer_key_on old_key_on
#define aica_mixer_key_off old_key_off
#define aica_mixer_pos old_pos
#define aica_mixer_start old_start
#define sV o_sV
#define sLock o_sLock
#define sLockReady o_sLockReady
#define sTlGain o_sTlGain
#define sLevelGain o_sLevelGain
#define sPanGain o_sPanGain
#define tables_init o_tables_init
#define sReverb o_sReverb
#define mix o_mix
#define p_open o_p_open
#define p_set_params o_p_set_params
#define p_writei o_p_writei
#define p_recover o_p_recover
#define sPcm o_sPcm
#define sDevRate o_sDevRate
#define sLatencyUs o_sLatencyUs
#define sStarted o_sStarted
#define pcm_open o_pcm_open
#define sPcmBuf o_sPcmBuf
#define fill_packet o_fill_packet
#define upsample o_upsample
#define mixer_thread o_mixer_thread
#define PACKET_PASSES O_PACKET_PASSES
#define PACKET_SAMPLES O_PACKET_SAMPLES
#define tap_append o_tap_append
#define aica_mixer_tap o_aica_mixer_tap
#define sTap o_sTap
#define sTapHead o_sTapHead
#define sPacket o_sPacket
#define sAudioOn o_sAudioOn
#define sOpenFails o_sOpenFails
#define alsa_open o_alsa_open
#define sLatency o_sLatency
#define p_close o_p_close
#define p_prepare o_p_prepare
#define snd_pcm_t o_snd_pcm_t
#define now_ms o_now_ms
#define voice_run o_voice_run
#define add_in o_add_in
#include OLD
#undef tap_append
#undef aica_mixer_tap
#undef sTap
#undef sTapHead
#undef sPacket
#undef sAudioOn
#undef sOpenFails
#undef alsa_open
#undef sLatency
#undef p_close
#undef p_prepare
#undef snd_pcm_t
#undef now_ms
#undef voice_run
#undef add_in
#undef TAP_FRAMES
#undef aica_mixer_key_on
#undef aica_mixer_key_off
#undef aica_mixer_pos
#undef aica_mixer_start
#undef sV
#undef sLock
#undef sLockReady
#undef sTlGain
#undef sLevelGain
#undef sPanGain
#undef tables_init
#undef sReverb
#undef mix
#undef p_open
#undef p_set_params
#undef p_writei
#undef p_recover
#undef sPcm
#undef sDevRate
#undef sLatencyUs
#undef sStarted
#undef pcm_open
#undef sPcmBuf
#undef fill_packet
#undef upsample
#undef mixer_thread
#undef PACKET_PASSES
#undef PACKET_SAMPLES
#include "../../../Platform/arm/aica_mixer_arm.c"
uint8_t *xbox_aica_ram; volatile unsigned char xbox_aica_regs[0x8000]; uint32_t xbox_aica_chan_base[64]; int aica_fw_running; XboxSettings gXboxCfg;
void aica_fw_pass(void) {} void arm_log(const char *f, ...) {} void arm_log_write(const char *s) {} int arm_cfg_int(const char *k, int d) { return d; } void xbox_fpu_setup(void) {} void arm_exit_now(void) { exit(0); }
static uint32_t seed = 1; static uint32_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; return seed ^= seed << 5; }
static double sec(void) { struct timespec t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return t.tv_sec + t.tv_nsec / 1e9; }
int main(int argc, char **argv) {
    const int voices = argc > 1 ? atoi(argv[1]) : 64, passes = argc > 2 ? atoi(argv[2]) : 20000;
    static int16_t a[200], b[200]; long bad = 0, loud = 0; double ta = 0, tb = 0; int p, i, c;
    { unsigned x; __asm__("vmrs %0, fpscr" : "=r"(x)); x |= 1u << 24; __asm__("vmsr fpscr, %0" : : "r"(x)); }
    xbox_aica_ram = malloc(AICA_RAM_SIZE); for (i = 0; i < (int)AICA_RAM_SIZE; i++) xbox_aica_ram[i] = (uint8_t)rnd();
    pthread_mutex_init(&sLock, 0); InitializeCriticalSection(&o_sLock); gXboxCfg.masterVolume = 80; sLockReady = o_sLockReady = 1; tables_init(); o_tables_init();
    xbox_aica_regs[0x2800] = 15; *(volatile uint32_t *)(xbox_aica_regs + 0x2000) = 15 << 8;
    for (p = 0; p < passes; p++) {
        for (c = 0; c < voices; c++) { volatile uint32_t *r = (volatile uint32_t *)(xbox_aica_regs + 0x80 * c);
            if (rnd() % 300 == 0 || p == 0) { uint32_t lea, lsa; old_key_off(c); aica_mixer_key_off(c); if (rnd() % 5 == 0 && p) continue;
                lea = rnd() % 4 == 0 ? rnd() % 60 + 1 : rnd() % 30000 + 1; lsa = rnd() % 3 ? rnd() % lea : 0;
                r[0] = (rnd() % 4) << 7 | (rnd() % 2 ? 0x200 : 0); r[2] = lsa; r[3] = lea; xbox_aica_chan_base[c] = (rnd() % (AICA_RAM_SIZE - 70000)) & ~31u;
                old_key_on(c); aica_mixer_key_on(c); }
            if (rnd() % 40 == 0 || p == 0) { r[6] = ((rnd() % 16 == 0 ? rnd() % 16 : rnd() % 4 ? 15 - rnd() % 3 : rnd() % 2) & 15) << 11 | (rnd() & 1023); r[9] = (rnd() % 16) << 8 | rnd() % 32; r[8] = (rnd() % 16) << 4; r[10] = (rnd() % 90 + 30) << 8; } }
        { double t0 = sec(), t1; o_mix(a, 100); t1 = sec(); mix(b); ta += t1 - t0; tb += sec() - t1; }
        for (i = 0; i < 200; i++) { if (a[i] != b[i]) { if (bad++ < 5) printf("pass %d sample %d: %d is %d\n", p, i, a[i], b[i]); } if (a[i] > 300 || a[i] < -300) loud++; }
        for (c = 0; c < voices; c++) if (old_pos(c) != aica_mixer_pos(c) && o_sV[c].playing) { if (bad++ < 5) printf("pass %d voice %d: at %u, should be %u\n", p, c, aica_mixer_pos(c), old_pos(c)); }
    }
    printf("%d voices, %d passes: %ld wrong, %ld of %ld samples loud; before %.2f s, now %.2f s\n", voices, passes, bad, loud, passes * 200L, ta, tb);
    return bad != 0; }
