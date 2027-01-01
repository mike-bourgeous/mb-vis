/*
 * Definitions shared by the source files of the MB::Vis::FastGL extension.
 */
#ifndef MB_VIS_FAST_GL_H_
#define MB_VIS_FAST_GL_H_

#include <math.h>
#include <stdatomic.h>
#include <ruby.h>

// This code doesn't use symbol lookup like GL apps should
#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
#endif
#include <GL/gl.h>
#include <GL/glu.h>
#include <GL/glext.h>

#include "input.h"
#include "window.h"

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

#ifdef __FILE_NAME__
# define LOG_FILE __FILE_NAME__ // Without the path
#else
# define LOG_FILE __FILE__
#endif

// Whether to print INFO_OUT messages (see FastGL.verbose=)
extern atomic_int verbose;

// For things that the user asked for, like debugging info.  Always printed.
#define PRINT_OUT(...) {\
	fprintf(stderr, "%s:%d: %s():\t", LOG_FILE, __LINE__, __func__);\
	fprintf(stderr, __VA_ARGS__);\
}

// For things that are only interesting when something is wrong.
#define INFO_OUT(...) { if (atomic_load_explicit(&verbose, memory_order_relaxed)) { PRINT_OUT(__VA_ARGS__); } }

/*
 * Behaves similarly to fprintf(stderr, ...), but adds file, line, and function
 * information, as well as a timestamp and the name of the current thread.
 */
#define ERROR_OUT(...) {\
	fprintf(stderr, "\e[0;1m%s:%d: %s():\t", LOG_FILE, __LINE__, __func__);\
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
	fprintf(stderr, "\e[0;1m%s:%d: %s():\t", LOG_FILE, __LINE__, __func__);\
	fprintf(stderr, __VA_ARGS__);\
	fprintf(stderr, ": %d (%s)\e[0m\n", errno, strerror(errno));\
}
// ^^^ *_OUT copied from libnlutils; TODO: replace with Ruby Logger ///////////

// Copied from glhtui headers

#define ERROR_OUT2(...) ERROR_OUT_EX(__VA_ARGS__)

#define WARNING_OUT(...) { PRINT_OUT("Warning: "); fprintf(stderr, __VA_ARGS__); }

#define DEBUG_OUT2(...) DEBUG_OUT_EX(__VA_ARGS__)

#define PREMUL(r, g, b, a) ((r)*(a)), ((g)*(a)), ((b)*(a)), (a)

#define SRGB(r, g, b, a) srgb_gamma(r), srgb_gamma(g), srgb_gamma(b), (a)

#define PREMUL_SRGB(r, g, b, a) (srgb_gamma(r) * (a)), (srgb_gamma(g) * (a)), (srgb_gamma(b) * (a)), (a)

// From fast_gl.c
int check_gl_errors(const char *msg);
int loop_interrupted(void);
void redraw_if_needed(void);

// From record.c
int recording_active(void);
void start_recording(const char *name);
void end_recording(void);
void finish_recording(void);
void save_next_png(void);
void toggle_png_frames(void);
void capture_frame(void);

// From input.c
// Information about mouse drags
typedef struct {
	int button;	// The mouse button number (see struct input_event)
	int drag;	// Whether the mouse button is currently held
	int dx;		// Change in x since last update
	int dy;		// Change in y since last update
	int old_x;	// Last x coordinate
	int old_y;	// Last y coordinate
	int start_x;	// x coordinate at start of drag
	int start_y;	// y coordinate at start of drag
} glhtui_mouse_drag;

extern glhtui_mouse_drag drag[6];

// Converts a color from sRGB to linear, as the window converts it back to sRGB
// after blending.
static inline float srgb_gamma(float f)
{
	return f <= 0.0405 ? f / 12.92 : powf((f + 0.055) / 1.055, 2.4);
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
