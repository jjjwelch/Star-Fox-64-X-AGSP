/* arm_window.h -- the console's one window and its OpenGL ES 2 context. */
#ifndef ARM_WINDOW_H
#define ARM_WINDOW_H
int arm_window_open(int *w, int *h);
void arm_window_loading(void);          /* the console's LOADING... picture, while the game starts */
void arm_window_own(void);              /* the context is this thread's */
void arm_window_release(void);
void arm_window_swap(void);
void *arm_window_proc(const char *name);
void arm_window_quit_check(void);       /* by the thread that draws, between two pictures */
void arm_window_quit(void);             /* by the thread that quits: black, and the screen held until RetroArch shows its own picture */
int arm_hold_screen(int argc, char **argv);
#endif
