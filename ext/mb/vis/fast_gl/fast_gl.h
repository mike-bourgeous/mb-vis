/*
 * Definitions shared by the source files of the MB::Vis::FastGL extension.
 */
#ifndef MB_VIS_FAST_GL_H_
#define MB_VIS_FAST_GL_H_

#include <pthread.h>
#include <ruby.h>

// This code doesn't use symbol lookup like GL apps should
#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
#endif
#ifndef GLX_GLXEXT_PROTOTYPES
#define GLX_GLXEXT_PROTOTYPES
#endif

#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glu.h>
#include <GL/glext.h>
#include <GL/glx.h>
#include <GL/glxext.h>
#include <X11/extensions/Xrandr.h>
#include <X11/keysym.h>
#include <X11/Xatom.h>

/* Check for needed features for vsync */
#if GLX_SGI_video_sync != 1
#error "GLX_SGI_video_sync OpenGL extension is required"
#endif /* GLX_SGI_video_sync */

// *_OUT copied from libnlutils; TODO: replace with Ruby Logger ///////////////
/*
 * DEBUG_OUT behaves similarly to fprintf(stderr, ...), but adds file, line,
 * and function information, as well as a timestamp and the name of the current
 * thread.
 */
#ifdef DEBUG
# define DEBUG_NEWLINE() fprintf(stderr, "\n")
# define DEBUG_OUT(...) { fprintf(stderr, "%s:%d: %s():\t", __FILE__, __LINE__, __func__); fprintf(stderr, __VA_ARGS__); }
# define DEBUG_OUT_EX(...) { fprintf(stderr, __VA_ARGS__); }
#else /* DEBUG */
# define DEBUG_NEWLINE()
# define DEBUG_OUT(...)
# define DEBUG_OUT_EX(...)
#endif /* DEBUG */

/*
 * Behaves similarly to printf(...), but adds file, line, and function
 * information, as well as a timestamp and the name of the current thread.
 */
#define INFO_OUT(...) {\
	fprintf(stderr, "%s:%d: %s():\t", __FILE__, __LINE__, __func__);\
	fprintf(stderr, __VA_ARGS__);\
}
#define INFO_OUT_EX(...) fprintf(stderr, __VA_ARGS__)

/*
 * Behaves similarly to fprintf(stderr, ...), but adds file, line, and function
 * information, as well as a timestamp and the name of the current thread.
 */
#define ERROR_OUT(...) {\
	fprintf(stderr, "\e[0;1m%s:%d: %s():\t", __FILE__, __LINE__, __func__);\
	fprintf(stderr, __VA_ARGS__);\
	fprintf(stderr, "\e[0m");\
}
#define ERROR_OUT_EX(...) {\
	fprintf(stderr, "\e[0;1m");\
	fprintf(stderr, __VA_ARGS__);\
	fprintf(stderr, "\e[0m");\
}

/*
 * Behaves similarly to perror(), but supports printf formatting and prints
 * file, line, and function information, as well as a timestamp and the name of
 * the current thread.
 */
#define ERRNO_OUT(...) {\
	fprintf(stderr, "\e[0;1m%s:%d: %s():\t", __FILE__, __LINE__, __func__);\
	fprintf(stderr, __VA_ARGS__);\
	fprintf(stderr, ": %d (%s)\e[0m\n", errno, strerror(errno));\
}
// ^^^ *_OUT copied from libnlutils; TODO: replace with Ruby Logger ///////////

// Copied from glhtui headers

#define ERROR_OUT2(...) ERROR_OUT_EX(__VA_ARGS__)

#define WARNING_OUT(...) { INFO_OUT("Warning: "); INFO_OUT_EX(__VA_ARGS__); }
#define WARNING_OUT2(...) INFO_OUT_EX(__VA_ARGS__)

#define DEBUG_OUT2(...) DEBUG_OUT_EX(__VA_ARGS__)

#define PREMUL(r, g, b, a) ((r)*(a)), ((g)*(a)), ((b)*(a)), (a)

#define SRGB(r, g, b, a) srgb_gamma(r), srgb_gamma(g), srgb_gamma(b), (a)

#define PREMUL_SRGB(r, g, b, a) (srgb_gamma(r) * (a)), (srgb_gamma(g) * (a)), (srgb_gamma(b) * (a)), (a)

/* Window information */
typedef struct {
	Display *dpy;
	int screen;
	Window win;
	GLXContext ctx;
	XSetWindowAttributes attr;
	int x, y;
	float refresh; // Refresh rate in Hz of the monitor the window opened on; 0 if unknown
	float aspect;
	unsigned int width, height;
	unsigned int depth;
	unsigned int fs:1;
	unsigned int resizing_disabled:1;
	unsigned int srgb:1;

	// Whether the window has been created and opengl initialized
	// TODO: allow multiple windows
	unsigned int opened:1;
	unsigned int initialized:1;

	// Whether the user asked to close the window (see event.c)
	unsigned int close_requested:1;

	// The thread that opened the window.  An OpenGL context only works in one
	// thread at a time, so nothing else may draw or use dpy.
	pthread_t owner;
} gl_window;

// From fast_gl.c
extern gl_window gl_win;

void window_resized(int x, int y, unsigned int width, unsigned int height);
void set_fullscreen(int fullscreen);
int check_gl_errors(const char *msg);
int loop_interrupted(void);
void enable_resizing(void);
void disable_resizing(void);

// From record.c
int recording_active(void);
void start_recording(const char *name);
void end_recording(void);
void finish_recording(void);
void save_next_png(void);
void toggle_png_frames(void);
void capture_frame(void);

// From event.c
// Information about mouse drags
typedef struct {
	int button;	// The X11 mouse button number
	int drag;	// Whether the mouse button is currently held
	int dx;		// Change in x since last update
	int dy;		// Change in y since last update
	int old_x;	// Last x coordinate
	int old_y;	// Last y coordinate
	int start_x;	// x coordinate at start of drag
	int start_y;	// y coordinate at start of drag
} glhtui_mouse_drag;

extern glhtui_mouse_drag drag[6];

void handle_events(void);

static inline float srgb_gamma(float f)
{
	if (gl_win.srgb) {
		return f <= 0.0405 ? f / 12.92 : powf((f + 0.055) / 1.055, 2.4);
	}

	return f;
}

static inline void htColor(float r, float g, float b, float a)
{
	glColor4f(SRGB(r, g, b, a));
}

static inline void htPremul(float r, float g, float b, float a)
{
	glColor4f(PREMUL_SRGB(r, g, b, a));
}

#endif /* MB_VIS_FAST_GL_H_ */
