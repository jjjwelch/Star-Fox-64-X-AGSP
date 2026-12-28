/* testgame.c -- the game's side of the test build (see testsdl.c): where the boot goes, and how fast its clock runs. */
#include "global.h"
#include "xbox_settings.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
extern int gTestSwaps; extern void Game_Update(void); extern int usleep(unsigned);
static int env(const char* n, int def) { const char* p = getenv(n); return p ? (int) strtol(p, 0, 0) : def; }
static void cfg(void) { const char* p = getenv("SB_CFG"); if (!p) return;
#define O(n) { const char* q = strstr(p, #n "="); if (q) gXboxCfg.n = atoi(q + sizeof(#n)); }
    O(widescreen) O(trSorted) O(fps60) O(frameTimes) O(hudWide) O(invincible) O(infiniteLives) O(rapidFire) O(betaCoin) O(enemyRedRadio) O(disableLOD) O(teamFaces) }
void T_Game_Update(void) {
    static int gone;
    cfg();
    if (!gone && gGameState == GSTATE_TITLE && (getenv("SB_LEVEL") || getenv("SB_STATE"))) {
        int l = env("SB_LEVEL", 0), i, g = 0, q = 0, x = 0; const char* c = getenv("SB_CP");
        gone = 1;
        gXboxCfg.skipBriefing = 1;
        if (c && l < XBOX_CP_LEVELS) { XboxCheckpoint* k = &gXboxCfg.cp[l]; sscanf(c, "%d,%d,%d", &k->ground, &k->progress, &k->index); k->set = 1; }
        gCurrentLevel = gNextLevel = l; gNextLevelPhase = env("SB_PHASE", 0); gNextGameState = env("SB_STATE", GSTATE_PLAY);
        if (gNextGameState == GSTATE_ENDING) { extern void Play_SetupStarfield(void); Play_SetupStarfield(); }
        gGameState = GSTATE_MAP; gLastGameState = GSTATE_MAP;
        for (i = 0; i < 4; i++) { gShieldAlpha[i] = 0; gLifeCount[i] = 2; }
    }
    { extern s32* gT_addr; extern s32 gT_val; extern int gT_at; if (gT_at && gTestSwaps >= gT_at) { *gT_addr += gT_val; gT_at = 0; } }
    Game_Update();
}
/* the logo's second, in pictures: every run comes to the same picture at the same number */
s32* gT_addr; s32 gT_val; int gT_at;
s32 T_Timer_CreateTask(u64 time, void (*action)(s32*, s32), s32* address, s32 value) { gT_addr = address; gT_val = value; gT_at = gTestSwaps + 10; return 0; }
void T_VerticalBlank(void) { static int pace = -1; if (pace < 0) pace = env("SB_PACE", 0); usleep(pace ? 16667 : 1500); }
/* ... and so are the radio's voices and the random numbers (not with SB_PACE) */
extern void Audio_PlayVoice(s32 msgId); extern s32 Audio_GetCurrentVoice(void); extern s32 Audio_GetCurrentVoiceStatus(void); extern OSTime osGetTime(void);
static int sVoice, sVoiceAt;
static int real(void) { static int p = -1; if (p < 0) p = env("SB_PACE", 0); return p; }
void T_Audio_PlayVoice(s32 id) { sVoice = id; sVoiceAt = gTestSwaps; Audio_PlayVoice(id); }
s32 T_Audio_GetCurrentVoice(void) { return real() ? Audio_GetCurrentVoice() : sVoice >= 4 && gTestSwaps < sVoiceAt + 90 ? sVoice : 0; }
s32 T_Audio_GetCurrentVoiceStatus(void) { return real() ? Audio_GetCurrentVoiceStatus() : sVoice >= 4 && gTestSwaps < sVoiceAt + 90 ? 1 : 0; }
OSTime T_osGetTime(void) { return real() ? osGetTime() : 12345678; }
