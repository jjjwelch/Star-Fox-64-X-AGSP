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

void arm_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* the display's beat, which the game's vertical blanks keep to: 60 a second, in step with the pictures shown */
void arm_display_beat(double us);
/* the game's pace (src/gfx/gfx_dc.c): wait for the end of a step of that many blanks; is the step it is on already over? then it goes without a picture */
void arm_pace(int blanks);
int arm_step_late(int blanks);
/* this picture is drawn over the last one (gfx_arm.c) */
void gfx_arm_open(void);
void gfx_arm_over(uint8_t r, uint8_t g, uint8_t b, uint8_t share);

/* input and quitting, once a frame from the render thread */
void arm_poll(void);
int arm_quit_requested(void);
void arm_exit_now(void);

/* pads (kos_maple_arm.c) */
void arm_pads_update(void);                    /* after SDL_PumpEvents */
#endif
