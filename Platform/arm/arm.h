/* arm.h -- what Platform/arm's files share. */
#ifndef ARM_H
#define ARM_H
#include <stdint.h>

/* sf64.ini (next to the program): key=value lines */
int arm_cfg_int(const char *key, int def);
float arm_cfg_float(const char *key, float def);

/* the log: sf64.log, rotated to sf64.prev.log at start */
void arm_log_open(void);
void arm_log_write(const char *s);

/* video: the window and the GLES2 context (SDL, KMS/DRM) */
int arm_video_open(int *w, int *h);          /* 0 ok */
void arm_video_swap(void);
void *arm_gl_proc(const char *name);
int arm_video_swap_interval(void);

/* input and quitting, once a frame from the render thread */
void arm_poll(void);
int arm_quit_requested(void);
void arm_exit_now(void);

/* pads (kos_maple_arm.c) */
void arm_pads_update(void);                    /* after SDL_PumpEvents */
#endif
