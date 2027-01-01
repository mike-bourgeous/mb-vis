/*
 * The window and its OpenGL context.  Only the thread that opens the window may
 * call these functions, or use OpenGL.
 *
 * Everything that depends on the window system is in window_glx.c.
 */
#ifndef MB_VIS_WINDOW_H_
#define MB_VIS_WINDOW_H_

#include <pthread.h>

typedef struct {
	unsigned int width, height;
	float aspect;
	float refresh; // Refresh rate in Hz of the monitor the window is on; 0 if unknown

	unsigned int opened:1;
	unsigned int fs:1; // Fullscreen
	unsigned int resizing_disabled:1;

	// Whether the user asked to close the window
	unsigned int close_requested:1;

	// Whether the window's size changed, or its contents were lost, since it
	// was last drawn
	unsigned int needs_redraw:1;

	// The thread that opened the window
	pthread_t owner;
} gl_window;

// TODO: allow multiple windows
extern gl_window gl_win;

int window_open(const char *title, unsigned int width, unsigned int height, int fullscreen, int vsync);
const char *window_error(void);
void window_close(void);

void window_poll(void);
int window_swap(void);

void window_raise(void);
void window_lower(void);
void window_set_borderless(int borderless);
void window_set_fullscreen(int fullscreen);
void window_enable_resizing(void);
void window_disable_resizing(void);

#endif /* MB_VIS_WINDOW_H_ */
