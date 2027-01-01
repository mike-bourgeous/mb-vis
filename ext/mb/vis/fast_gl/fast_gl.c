/*
 * MB::Vis::FastGL: OpenGL window creation code.
 *
 * Copied from a personal project called glhtui, which in turn was loosely
 * based on the glx OpenGL initialization code from the Neon-Helium game
 * development tutorials.
 *
 * Only one window may exist per instance of the program.
 */

#include <ruby.h>

// This code doesn't use symbol lookup like GL apps should
#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
#endif
#ifndef GLX_GLXEXT_PROTOTYPES
#define GLX_GLXEXT_PROTOTYPES
#endif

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
 * DEBUG_OUT behaves similarly to fprintf(stdout, ...), but adds file, line,
 * and function information, as well as a timestamp and the name of the current
 * thread.
 */
#ifdef DEBUG
# define DEBUG_NEWLINE() printf("\n")
# define DEBUG_OUT(...) { printf("%s:%d: %s():\t", __FILE__, __LINE__, __func__); printf(__VA_ARGS__); }
# define DEBUG_OUT_EX(...) { printf(__VA_ARGS__); }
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
	printf("%s:%d: %s():\t", __FILE__, __LINE__, __func__);\
	printf(__VA_ARGS__);\
}
#define INFO_OUT_EX(...) printf(__VA_ARGS__)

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


// Including this here to avoid a dependency on libmotif-dev.  This is just for
// borderless windows.  On 32-bit systems, each field is 32 bits.  On 64-bit
// systems, each field is 64 bits.
// See https://stackoverflow.com/questions/1904445/borderless-windows-on-linux
struct motif_hints {
	unsigned long flags;
	unsigned long functions;
	unsigned long decorations;
	long input_mode;
	unsigned long status;
};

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
} gl_window;

// TODO: make parameter?
static gl_window gl_win = { .opened = 0, .initialized = 0 };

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

// TODO Call this from the X11 event loop when the window is resized
static void window_resized(int x, int y, unsigned int width, unsigned int height)
{
	// TODO: update gl_win.refresh with get_refresh_rate() here, before the
	// early return below, as moving to another monitor can change the rate
	// without changing the window's size.

	// Prevent possible division by zero
	if(height == 0) {
		height = 1;
	}

	if(gl_win.resizing_disabled || (width == gl_win.width && height == gl_win.height)) {
		return;
	}

	INFO_OUT("Window resized: x=%d, y=%d, w=%d, h=%d\n", x, y, width, height);

	gl_win.x = x;
	gl_win.y = y;
	gl_win.width = width;
	gl_win.height = height;
	gl_win.aspect = (float)width / (float)height;

	/* Reset the viewport and perspective transformation */
	glViewport(0, 0, width, height);
	glMatrixMode(GL_PROJECTION);
	glLoadIdentity();
	gluPerspective(60.0, (GLfloat)width / (GLfloat)height, 0.1, 100.0);
	glMatrixMode(GL_MODELVIEW);

	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	glXSwapBuffers(gl_win.dpy, gl_win.win);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	glXSwapBuffers(gl_win.dpy, gl_win.win);
}

// FIXME: this doesn't always work with kwin (but sometimes it does; maybe newer version fixed it?)
static void raise_window(void)
{
	INFO_OUT("Bringing window to foreground.\n");

	XSetInputFocus(gl_win.dpy, gl_win.win, RevertToPointerRoot, CurrentTime);
	XRaiseWindow(gl_win.dpy, gl_win.win);
	XFlush(gl_win.dpy);
}

static void lower_window(void)
{
	XLowerWindow(gl_win.dpy, gl_win.win);
	XFlush(gl_win.dpy);
}

static void set_borderless(int borderless)
{
	if (gl_win.resizing_disabled) {
		WARNING_OUT("Not setting borderless because resizing is disabled.\n");
		return;
	}

	INFO_OUT("Setting borderless to %s\n", borderless ? "no border" : "with border");

	// Set borderless windows
	// 2 is decorations bit, so decorations being 1 or 0 will set or clear decorations
	Atom motif = XInternAtom(gl_win.dpy, "_MOTIF_WM_HINTS", False);
	XChangeProperty(
			gl_win.dpy,
			gl_win.win,
			motif,
			motif,
			32,
			PropModeReplace,
			(unsigned char *)&(struct motif_hints){ .flags = 2, .decorations = !borderless },
			sizeof(struct motif_hints) / sizeof(long)
			);
	XFlush(gl_win.dpy);

	// TODO: preserve internal dimensions by getting window frame size and subtracting/adding
}

// See https://specifications.freedesktop.org/wm-spec/wm-spec-latest.html#idm46035372536800
// See https://stackoverflow.com/questions/4345224/x11-xlib-window-always-on-top
static void set_fullscreen(int fullscreen)
{
	if (gl_win.resizing_disabled) {
		WARNING_OUT("Not setting fullscreen because resizing is disabled.\n");
		return;
	}

	INFO_OUT("Setting fullscreen to %d\n", fullscreen);

	Atom wm_fullscreen = XInternAtom(gl_win.dpy, "_NET_WM_STATE_FULLSCREEN", True);
	Atom wm_state = XInternAtom(gl_win.dpy, "_NET_WM_STATE", True);
	XEvent event = {
		.xclient = {
			.type = ClientMessage,
			.display = gl_win.dpy,
			.window = gl_win.win,
			.message_type = wm_state,
			.format = 32,
			.data.l = {
				fullscreen ? 1 : 0,	// Add for fullscreen, remove otherwise
				wm_fullscreen,		// First property changed
				0,			// Second property changed
				1,			// Source indication (1 = normal application, 2 = direct user action)
			},
		}
	};

	XSendEvent(gl_win.dpy, DefaultRootWindow(gl_win.dpy), False, SubstructureNotifyMask, &event);
	XFlush(gl_win.dpy);

	gl_win.fs = !!fullscreen;
}

static unsigned int tcount = 0;	/* Vertical retrace counter */

/* Return value: number of refreshes since last swap
 * skip: number of traces to skip before swapping
 */
static int swap_buffers_sync(void)
{
	unsigned int tcount2 = tcount; /* vertical retrace counter */
	unsigned int diff;

	glXSwapBuffers(gl_win.dpy, gl_win.win);
	glXGetVideoSyncSGI(&tcount2);

	diff = tcount2 - tcount;
	tcount = tcount2;

	return diff;
}

/*
 * Prints and clears all pending OpenGL errors to stderr, prefixed with the
 * given message.
 */
static int check_gl_errors(const char *msg)
{
	GLenum error;
	int ret = 0;

	// TODO: make it possible to get these errors into Ruby
	while((error = glGetError()) != GL_NO_ERROR) {
		ERROR_OUT("%s: OpenGL error: 0x%04x (%s)\n", msg, error, gluErrorString(error));
		ret = ret || error;
	}

	return ret;
}


// Turns vsync on or off, if the driver allows it.  Calling glXSwapIntervalSGI
// without driver support causes an X error, which ends the process.
static void set_vsync(int enable)
{
	const char *extensions = glXQueryExtensionsString(gl_win.dpy, gl_win.screen);

	if (!extensions || !gluCheckExtension((const GLubyte *)"GLX_SGI_swap_control", (const GLubyte *)extensions)) {
		WARNING_OUT("Can't control vsync; GLX_SGI_swap_control is not supported.\n");
		return;
	}

	glXSwapIntervalSGI(enable ? 1 : 0);
}

/* OpenGL initialization function (returns nonzero on error) */
static int init_gl(int enable_srgb, int enable_vsync)
{
	if (!gl_win.opened) {
		ERROR_OUT("Window does not exist yet\n");
		return 1;
	}

	if (gl_win.initialized) {
		ERROR_OUT("OpenGL already initialized\n");
		return 1;
	}

	if (enable_srgb) {
		gl_win.srgb = 1;
		glEnable(GL_FRAMEBUFFER_SRGB);
	}

	// https://davidgow.net/musings/nvidia-opengl-debug-output.html
	glDebugMessageControl(GL_DONT_CARE, GL_DONT_CARE, GL_DONT_CARE, 0, 0, GL_TRUE);

	glDisable(GL_DEPTH_TEST);
	glDepthFunc(GL_LEQUAL);
	glClearDepth(1.0);

	glShadeModel(GL_SMOOTH);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glClearColor(SRGB(0.027, 0.13, 0.176, 0.0));

	glHint(GL_PERSPECTIVE_CORRECTION_HINT, GL_NICEST);

	glFlush();

	set_vsync(enable_vsync);

	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	swap_buffers_sync();
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	swap_buffers_sync();

	int clip_planes;
	glGetIntegerv(GL_MAX_CLIP_PLANES, &clip_planes);
	INFO_OUT("OpenGL supports %d clip planes\n", clip_planes);

	gl_win.initialized = 1;

	return check_gl_errors("Init");
}


static void release_context(void)
{
	/* Release our rendering context */
	if(gl_win.ctx)
	{
		if(!glXMakeCurrent(gl_win.dpy, None, NULL))
		{
			ERROR_OUT2("Could not release drawing context.\n");
		}
		glXDestroyContext(gl_win.dpy, gl_win.ctx);
		gl_win.ctx = NULL;
	}
}

/* This function cleans up after our program */
static void kill_window(void)
{
	/* Clear the display */
	glClear(GL_COLOR_BUFFER_BIT);
	swap_buffers_sync();
	glClear(GL_COLOR_BUFFER_BIT);
	swap_buffers_sync();

	release_context();
	XCloseDisplay(gl_win.dpy);
	memset(&gl_win, 0, sizeof(gl_window));
}

static void enable_resizing(void)
{
	gl_win.resizing_disabled = 0;

	XSizeHints hints = {
		.flags = PMinSize,
		.min_width = 100,
		.min_height = 100,
	};

	XSetWMNormalHints(gl_win.dpy, gl_win.win, &hints);

	gl_win.attr.event_mask |= StructureNotifyMask;
	gl_win.attr.event_mask &= ~ResizeRedirectMask;
	XChangeWindowAttributes(gl_win.dpy, gl_win.win, CWEventMask, &gl_win.attr);
}

// Returns the length of the overlap between two ranges, or 0 if they don't overlap.
static long overlap(long start1, long length1, long start2, long length2)
{
	long start = start1 > start2 ? start1 : start2;
	long end1 = start1 + length1;
	long end2 = start2 + length2;
	long end = end1 < end2 ? end1 : end2;

	return end > start ? end - start : 0;
}

// Returns the refresh rate in Hz of the given mode, or 0 if it isn't known.
static float mode_refresh_rate(const XRRScreenResources *res, RRMode id)
{
	for (int i = 0; i < res->nmode; i++) {
		const XRRModeInfo *mode = &res->modes[i];

		if (mode->id != id) {
			continue;
		}

		double vtotal = mode->vTotal;
		if (mode->modeFlags & RR_DoubleScan) {
			vtotal *= 2;
		}
		if (mode->modeFlags & RR_Interlace) {
			vtotal /= 2;
		}

		double pixels = mode->hTotal * vtotal;
		return pixels > 0 ? mode->dotClock / pixels : 0;
	}

	return 0;
}

/*
 * Returns the current refresh rate in Hz of the monitor showing the largest
 * part of the window (or of the first active monitor, if none shows it), or 0
 * if the X server can't say.
 */
static float get_refresh_rate(Display *dpy, Window win)
{
	int event_base, error_base, major, minor;

	// XRRGetScreenResourcesCurrent needs version 1.3
	if (!XRRQueryExtension(dpy, &event_base, &error_base) ||
			!XRRQueryVersion(dpy, &major, &minor) ||
			major < 1 || (major == 1 && minor < 3)) {
		return 0;
	}

	XWindowAttributes attr;
	Window child;
	int x, y;
	if (!XGetWindowAttributes(dpy, win, &attr) ||
			!XTranslateCoordinates(dpy, win, attr.root, 0, 0, &x, &y, &child)) {
		return 0;
	}

	// "Current" avoids polling the hardware for changes, which can be slow
	XRRScreenResources *res = XRRGetScreenResourcesCurrent(dpy, attr.root);
	if (!res) {
		return 0;
	}

	RRMode best_mode = None;
	long best_area = -1;
	for (int i = 0; i < res->ncrtc; i++) {
		XRRCrtcInfo *crtc = XRRGetCrtcInfo(dpy, res, res->crtcs[i]);
		if (!crtc) {
			continue;
		}

		long area = overlap(x, attr.width, crtc->x, crtc->width) *
			overlap(y, attr.height, crtc->y, crtc->height);

		if (crtc->mode != None && area > best_area) {
			best_mode = crtc->mode;
			best_area = area;
		}

		XRRFreeCrtcInfo(crtc);
	}

	float refresh = mode_refresh_rate(res, best_mode);

	XRRFreeScreenResources(res);

	return refresh;
}

/*
 * Returns a visual with the most antialiasing samples available, up to 16, or
 * NULL if there is no suitable visual.  The caller must XFree the result.
 */
static XVisualInfo *choose_visual(Display *dpy, int screen, int double_buffered)
{
	static const int sample_counts[] = { 16, 8, 4, 2, 0 };

	for (size_t i = 0; i < sizeof(sample_counts) / sizeof(sample_counts[0]); i++) {
		int samples = sample_counts[i];
		int attrs[] = {
			GLX_RGBA,
			GLX_RED_SIZE, 8,
			GLX_GREEN_SIZE, 8,
			GLX_BLUE_SIZE, 8,
			GLX_ALPHA_SIZE, 8,
			GLX_DEPTH_SIZE, 16,
			GLX_SAMPLE_BUFFERS, samples > 0,
			GLX_SAMPLES, samples,
			double_buffered ? GLX_DOUBLEBUFFER : None,
			None
		};

		XVisualInfo *vi = glXChooseVisual(dpy, screen, attrs);
		if (vi) {
			INFO_OUT("Using %dx antialiasing\n", samples);
			return vi;
		}
	}

	return NULL;
}

/* This function creates the GLX window */
static int create_window(char *title, unsigned int *width, unsigned int *height, int fullscreen)
{
	if (gl_win.opened) {
		ERROR_OUT("Window already exists\n");
		return 1;
	}

	XVisualInfo *vi;
	int glx_major_version, glx_minor_version;
	Window win_dummy;
	unsigned int border_dummy;

	XClassHint class_hint;

	DEBUG_OUT("Asking for %ix%i %s called %s\n", *width, *height, fullscreen ? "fullscreen mode" : "window", title);


	if(!(gl_win.dpy = XOpenDisplay(NULL))) {
		ERROR_OUT("Unable to open X display\n");
		return -1;
	}
	gl_win.screen = DefaultScreen(gl_win.dpy);

	if((vi = choose_visual(gl_win.dpy, gl_win.screen, 1)) == NULL)
	{
		ERROR_OUT2("Could not choose double buffered visual.  Trying single buffered.\n");
		if((vi = choose_visual(gl_win.dpy, gl_win.screen, 0)) == NULL) {
			ERROR_OUT2("Could not create OpenGL visual.\n");
			return -1;
		}
	}

	glXQueryVersion(gl_win.dpy, &glx_major_version, &glx_minor_version);
	DEBUG_OUT("glX Version %d.%d\n", glx_major_version, glx_minor_version);

	if(!(gl_win.ctx = glXCreateContext(gl_win.dpy, vi, 0, True))) {
		ERROR_OUT2("Could not create rendering context.\n");
		XFree(vi);
		return -1;
	}

	gl_win.attr.colormap = XCreateColormap(gl_win.dpy, RootWindow(gl_win.dpy, vi->screen), vi->visual, AllocNone);
	gl_win.attr.border_pixel = 0;

	DEBUG_OUT("Creating window\n");

	gl_win.attr.event_mask = ExposureMask | KeyPressMask | KeyReleaseMask | PointerMotionMask |
		ButtonPressMask | ButtonReleaseMask | StructureNotifyMask | SubstructureRedirectMask;

	gl_win.win = XCreateWindow(gl_win.dpy, RootWindow(gl_win.dpy, vi->screen),
			0, 0, *width, *height, 0,
			vi->depth, InputOutput, vi->visual,
			CWBorderPixel | CWColormap | CWEventMask,
			&gl_win.attr);

	XSetStandardProperties(gl_win.dpy, gl_win.win, title, title, None, NULL, 0, NULL);

	XFree(vi);

	// Ask for window close notifications
	Atom wm_delete = XInternAtom(gl_win.dpy, "WM_DELETE_WINDOW", True);
	XSetWMProtocols(gl_win.dpy, gl_win.win, &wm_delete, 1);

	// Set the PID so the window can be found by PID and vice versa
	Atom wm_pid = XInternAtom(gl_win.dpy, "_NET_WM_PID", False);
	Atom prop_cardinal = XInternAtom(gl_win.dpy, "CARDINAL", True);
	XChangeProperty(
			gl_win.dpy,
			gl_win.win,
			wm_pid,
			prop_cardinal,
			32, // 32 means "long", not "32 bits", so it could be 64
			PropModeReplace,
			(unsigned char *)&(unsigned long){getpid()},
			1
			);

	class_hint.res_name = title;
	class_hint.res_class = title;
	XSetClassHint(gl_win.dpy, gl_win.win, &class_hint);

	XMapRaised(gl_win.dpy, gl_win.win);

	enable_resizing();
	set_fullscreen(fullscreen);

	XFlush(gl_win.dpy);

	// Connect the rendering context to the window
	glXMakeCurrent(gl_win.dpy, gl_win.win, gl_win.ctx);
	if(!glXIsDirect(gl_win.dpy, gl_win.ctx)) {
		WARNING_OUT("DRI (Direct Rendering) not detected.  Check for the necessary libraries.\n");
	}

	// Set OpenGL viewport size/shape to match window
	XGetGeometry(gl_win.dpy, gl_win.win, &win_dummy, &gl_win.x, &gl_win.y, width, height,
		     &border_dummy, &gl_win.depth);
	window_resized(gl_win.x, gl_win.y, *width, *height);

	// The window manager may still move the window to another monitor after this
	gl_win.refresh = get_refresh_rate(gl_win.dpy, gl_win.win);
	INFO_OUT("Current refresh rate is %.4fHz\n", gl_win.refresh);

	gl_win.opened = 1;

	return 0;
}

/*
 * Creates an OpenGL window (call this *before* calling init_gl).
 */
static VALUE ruby_create_window(__attribute__((__unused__)) VALUE self, VALUE title, VALUE width, VALUE height, VALUE fullscreen)
{
	char *c_title = StringValuePtr(title);
	unsigned int c_width = FIX2INT(width);
	unsigned int c_height = FIX2INT(height);
	int c_fullscreen = RTEST(fullscreen);

	int ret = create_window(c_title, &c_width, &c_height, c_fullscreen);

	if (ret) {
		rb_raise(rb_eRuntimeError, "Unable to create the application window");
	}

	return rb_ary_new3(2, INT2FIX(c_width), INT2FIX(c_height));
}

static VALUE ruby_kill_window(__attribute__((__unused__)) VALUE self)
{
	if (!gl_win.opened) {
		rb_raise(rb_eRuntimeError, "Cannot close the window; it has not yet been opened");
	}

	kill_window();

	return Qnil;
}

static VALUE ruby_raise_window(__attribute__((__unused__)) VALUE self)
{
	if (!gl_win.initialized) {
		rb_raise(rb_eRuntimeError, "Cannot raise window; GL is not initialized");
	}

	raise_window();

	return Qnil;
}

static VALUE ruby_lower_window(__attribute__((__unused__)) VALUE self)
{
	if (!gl_win.initialized) {
		rb_raise(rb_eRuntimeError, "Cannot lower window; GL is not initialized");
	}

	lower_window();

	return Qnil;
}

static VALUE ruby_set_borderless(__attribute__((__unused__)) VALUE self, VALUE borderless)
{
	if (!gl_win.initialized) {
		rb_raise(rb_eRuntimeError, "Cannot go borderless; GL is not initialized");
	}

	set_borderless(RTEST(borderless));

	return Qnil;
}

/*
 * Initializes OpenGL with srgb on/off and vsync on/off (call after calling create_window).
 */
static VALUE ruby_init_gl(__attribute__((__unused__)) VALUE self, VALUE srgb, VALUE vsync)
{
	int ret = init_gl(RTEST(srgb), RTEST(vsync));

	if (ret) {
		rb_raise(rb_eRuntimeError, "Unable to initialize OpenGL");
	}

	return Qnil;
}

/*
 * Swaps the front and back buffers during the next display refresh cycle.
 * Returns the number of elapsed refresh cycles since the last swap.
 */
static VALUE ruby_swap_buffers_sync(__attribute__((__unused__)) VALUE self)
{
	if (!gl_win.initialized) {
		rb_raise(rb_eRuntimeError, "Cannot swap buffers; GL is not initialized");
	}

	int elapsed = swap_buffers_sync();
	return INT2FIX(elapsed);
}

static VALUE ruby_clear(__attribute__((__unused__)) VALUE self)
{
	if (!gl_win.initialized) {
		rb_raise(rb_eRuntimeError, "Cannot clear; GL is not initialized");
	}

	glClear(GL_DEPTH_BUFFER_BIT | GL_COLOR_BUFFER_BIT);

	return Qnil;
}


void Init_fast_gl(void)
{
	VALUE mb = rb_define_module("MB");
	VALUE vis = rb_define_module_under(mb, "Vis");
	VALUE fast_gl = rb_define_module_under(vis, "FastGL");

	rb_define_module_function(fast_gl, "create_window", ruby_create_window, 4);
	rb_define_module_function(fast_gl, "kill_window", ruby_kill_window, 0);
	rb_define_module_function(fast_gl, "raise_window", ruby_raise_window, 0);
	rb_define_module_function(fast_gl, "lower_window", ruby_lower_window, 0);
	rb_define_module_function(fast_gl, "set_borderless", ruby_set_borderless, 1);
	rb_define_module_function(fast_gl, "init_gl", ruby_init_gl, 2);
	rb_define_module_function(fast_gl, "swap_buffers_sync", ruby_swap_buffers_sync, 0);
	rb_define_module_function(fast_gl, "clear", ruby_clear, 0);

	RB_GC_GUARD(fast_gl); // TODO: remove when fast_gl is used
}
