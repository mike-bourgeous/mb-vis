/*
 * MB::Vis::FastGL: OpenGL window creation code.
 *
 * Copied from a personal project called glhtui, which in turn was loosely
 * based on the glx OpenGL initialization code from the Neon-Helium game
 * development tutorials.
 *
 * Only one window may exist per instance of the program.
 */

#include "fast_gl.h"
#include "vis.h"

#include <numo/narray.h>
#include <ruby/thread.h>
#include <stdatomic.h>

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

// The X protocol uses 16 bits for sizes, and some servers treat them as signed
#define MAX_WINDOW_SIZE 32767

// TODO: make parameter?
gl_window gl_win = { .opened = 0, .initialized = 0 };

// X errors on the window's display.  Xlib ends the process for these by default.
#define MAX_X_ERRORS_PRINTED 20
static unsigned int x_error_count;
static char x_error_text[160]; // The first error since the window started opening
static XErrorHandler previous_x_handler;

static int handle_x_error(Display *dpy, XErrorEvent *event)
{
	// Xlib only has one handler for the whole process, so leave errors from
	// other libraries' displays to them.
	if (dpy != gl_win.dpy) {
		return previous_x_handler ? previous_x_handler(dpy, event) : 0;
	}

	char text[80];
	XGetErrorText(dpy, event->error_code, text, sizeof(text));

	if (x_error_count++ == 0) {
		snprintf(x_error_text, sizeof(x_error_text), "%s (X request %d.%d)",
				text, event->request_code, event->minor_code);
	}

	// Something that fails in every frame shouldn't flood the terminal
	if (x_error_count <= MAX_X_ERRORS_PRINTED) {
		ERROR_OUT("X error: %s (request %d.%d)%s\n", text, event->request_code, event->minor_code,
				x_error_count == MAX_X_ERRORS_PRINTED ? "; hiding any more errors" : "");
	}

	return 0;
}

static void catch_x_errors(void)
{
	x_error_count = 0;
	x_error_text[0] = 0;
	previous_x_handler = XSetErrorHandler(handle_x_error);
}

static void restore_x_errors(void)
{
	// Something else may have replaced our handler since
	XErrorHandler current = XSetErrorHandler(previous_x_handler);
	if (current != handle_x_error) {
		XSetErrorHandler(current);
	}
}

// Called from the X11 event loop when the window is moved or resized
void window_resized(int x, int y, unsigned int width, unsigned int height)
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
void set_fullscreen(int fullscreen)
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

	XSendEvent(gl_win.dpy, DefaultRootWindow(gl_win.dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &event);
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
int check_gl_errors(const char *msg)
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

// Releases everything from create_window, even if it only got part of the way.
static void close_display(void)
{
	release_context();
	XCloseDisplay(gl_win.dpy);
	restore_x_errors();
	memset(&gl_win, 0, sizeof(gl_window));
}

/* This function cleans up after our program */
static void kill_window(void)
{
	/* Clear the display */
	glClear(GL_COLOR_BUFFER_BIT);
	swap_buffers_sync();
	glClear(GL_COLOR_BUFFER_BIT);
	swap_buffers_sync();

	close_display();
}

// Keeps the window at its current size, e.g. while recording.
void disable_resizing(void)
{
	gl_win.resizing_disabled = 1;

	XSizeHints hints = {
		.flags = PMinSize | PMaxSize,
		.min_width = gl_win.width,
		.min_height = gl_win.height,
		.max_width = gl_win.width,
		.max_height = gl_win.height,
	};

	XSetWMNormalHints(gl_win.dpy, gl_win.win, &hints);
}

void enable_resizing(void)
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

/*
 * This function creates the GLX window.  Returns nonzero on error; call
 * close_display after that if gl_win.dpy is set.
 */
static int open_window(char *title, unsigned int *width, unsigned int *height, int fullscreen)
{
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
	catch_x_errors();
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

	// Programs that use _NET_WM_PID (e.g. wmctrl) expect this as well
	char hostname[256] = "";
	gethostname(hostname, sizeof(hostname) - 1);
	XChangeProperty(
			gl_win.dpy,
			gl_win.win,
			XA_WM_CLIENT_MACHINE,
			XA_STRING,
			8,
			PropModeReplace,
			(unsigned char *)hostname,
			strlen(hostname)
			);

	class_hint.res_name = title;
	class_hint.res_class = title;
	XSetClassHint(gl_win.dpy, gl_win.win, &class_hint);

	XMapRaised(gl_win.dpy, gl_win.win);

	enable_resizing();
	set_fullscreen(fullscreen);

	XFlush(gl_win.dpy);

	// Connect the rendering context to the window
	if (!glXMakeCurrent(gl_win.dpy, gl_win.win, gl_win.ctx)) {
		ERROR_OUT2("Could not use rendering context.\n");
		return -1;
	}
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

	// Wait for any errors from the requests above
	XSync(gl_win.dpy, False);
	if (x_error_count) {
		return -1;
	}

	gl_win.owner = pthread_self();
	gl_win.opened = 1;

	return 0;
}

static int create_window(char *title, unsigned int *width, unsigned int *height, int fullscreen)
{
	x_error_text[0] = 0;

	int ret = open_window(title, width, height, fullscreen);
	if (ret && gl_win.dpy) {
		close_display();
	}

	return ret;
}

// Raises an error if the window belongs to another thread.
static void check_owner(void)
{
	if (gl_win.opened && !pthread_equal(gl_win.owner, pthread_self())) {
		rb_raise(rb_eThreadError, "The window can only be used by the thread that opened it");
	}
}

/*
 * Creates an OpenGL window (call this *before* calling init_gl).  Only the
 * thread that calls this can use the window.
 */
static VALUE ruby_create_window(__attribute__((__unused__)) VALUE self, VALUE title, VALUE width, VALUE height, VALUE fullscreen)
{
	char *c_title = StringValueCStr(title); // raises an error for null bytes
	int int_width = NUM2INT(width);
	int int_height = NUM2INT(height);
	int c_fullscreen = RTEST(fullscreen);

	if (int_width < 1 || int_width > MAX_WINDOW_SIZE || int_height < 1 || int_height > MAX_WINDOW_SIZE) {
		rb_raise(rb_eArgError, "Window size must be from 1x1 to %dx%d (got %dx%d)",
				MAX_WINDOW_SIZE, MAX_WINDOW_SIZE, int_width, int_height);
	}

	if (gl_win.opened) {
		rb_raise(rb_eRuntimeError, "The application window already exists");
	}

	unsigned int c_width = int_width;
	unsigned int c_height = int_height;

#ifdef HAVE_RB_THREAD_LOCK_NATIVE_THREAD
	// Ruby can move its threads between native threads (RUBY_MN_THREADS=1),
	// but OpenGL contexts belong to a native thread.
	rb_thread_lock_native_thread();
#endif

	int ret = create_window(c_title, &c_width, &c_height, c_fullscreen);

	if (ret) {
		rb_raise(rb_eRuntimeError, "Unable to create the application window%s%s",
				x_error_text[0] ? ": " : "", x_error_text);
	}

	RB_GC_GUARD(title);

	return rb_ary_new3(2, INT2FIX(c_width), INT2FIX(c_height));
}

static VALUE ruby_kill_window(__attribute__((__unused__)) VALUE self)
{
	if (!gl_win.opened) {
		rb_raise(rb_eRuntimeError, "Cannot close the window; it has not yet been opened");
	}
	check_owner();

	kill_window();

	return Qnil;
}

// Returns true if the window has been opened and not closed.
static VALUE ruby_is_open(__attribute__((__unused__)) VALUE self)
{
	return gl_win.opened ? Qtrue : Qfalse;
}

static VALUE ruby_raise_window(__attribute__((__unused__)) VALUE self)
{
	if (!gl_win.initialized) {
		rb_raise(rb_eRuntimeError, "Cannot raise window; GL is not initialized");
	}
	check_owner();

	raise_window();

	return Qnil;
}

static VALUE ruby_lower_window(__attribute__((__unused__)) VALUE self)
{
	if (!gl_win.initialized) {
		rb_raise(rb_eRuntimeError, "Cannot lower window; GL is not initialized");
	}
	check_owner();

	lower_window();

	return Qnil;
}

static VALUE ruby_set_borderless(__attribute__((__unused__)) VALUE self, VALUE borderless)
{
	if (!gl_win.initialized) {
		rb_raise(rb_eRuntimeError, "Cannot go borderless; GL is not initialized");
	}
	check_owner();

	set_borderless(RTEST(borderless));

	return Qnil;
}

/*
 * Initializes OpenGL with srgb on/off and vsync on/off (call after calling create_window).
 */
static VALUE ruby_init_gl(__attribute__((__unused__)) VALUE self, VALUE srgb, VALUE vsync)
{
	check_owner();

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
	check_owner();

	int elapsed = swap_buffers_sync();
	return INT2FIX(elapsed);
}

/*
 * Handles pending window events (e.g. resizing, keyboard, mouse).  Returns
 * false if the user asked to close the window, true otherwise.
 */
static VALUE ruby_handle_events(__attribute__((__unused__)) VALUE self)
{
	if (!gl_win.initialized) {
		rb_raise(rb_eRuntimeError, "Cannot handle events; GL is not initialized");
	}
	check_owner();

	handle_events();

	return gl_win.close_requested ? Qfalse : Qtrue;
}

static VALUE ruby_clear(__attribute__((__unused__)) VALUE self)
{
	if (!gl_win.initialized) {
		rb_raise(rb_eRuntimeError, "Cannot clear; GL is not initialized");
	}
	check_owner();

	glClear(GL_DEPTH_BUFFER_BIT | GL_COLOR_BUFFER_BIT);

	return Qnil;
}


/*
 * Starts the visualization system, which accepts commands from push.
 */
static VALUE ruby_vis_init(__attribute__((__unused__)) VALUE self)
{
	if (!gl_win.initialized) {
		rb_raise(rb_eRuntimeError, "Cannot start visualization; GL is not initialized");
	}
	check_owner();

	if (vis_state.datasets) {
		rb_raise(rb_eRuntimeError, "Visualization was already started");
	}

	if (vis_init()) {
		rb_raise(rb_eRuntimeError, "Unable to start visualization");
	}

	return Qnil;
}

// Runs pending commands and draws one frame.
static void draw_frame(void)
{
	vis_update();

	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	vis_draw();
	capture_frame();
}

/*
 * Runs pending commands and draws one frame.  Does not swap
 * buffers.
 */
static VALUE ruby_vis_draw(__attribute__((__unused__)) VALUE self)
{
	if (!gl_win.initialized || !vis_state.datasets) {
		rb_raise(rb_eRuntimeError, "Cannot draw; visualization was not started");
	}
	check_owner();

	draw_frame();

	return Qnil;
}

// Set by other threads to ask frame_loop to return
static atomic_int interrupted;

// Returns nonzero if Ruby is waiting for frame_loop to return.
int loop_interrupted(void)
{
	return atomic_load(&interrupted);
}

// Ruby calls this from another thread, e.g. for Ctrl-C or Thread#kill.
static void interrupt_loop(__attribute__((__unused__)) void *data)
{
	atomic_store(&interrupted, 1);
}

// Runs without the GVL, so nothing called from here may use Ruby.
static void *frame_loop(__attribute__((__unused__)) void *data)
{
	while (!loop_interrupted()) {
		handle_events();
		if (gl_win.close_requested) {
			break;
		}

		draw_frame();
		swap_buffers_sync();
	}

	return NULL;
}

/*
 * Handles events and displays frames until the user closes the window.  Other
 * Ruby threads keep running in the meantime, and can't slow down the display,
 * because this doesn't hold Ruby's global lock (GVL).
 */
static VALUE ruby_vis_loop(__attribute__((__unused__)) VALUE self)
{
	if (!gl_win.initialized || !vis_state.datasets) {
		rb_raise(rb_eRuntimeError, "Cannot draw; visualization was not started");
	}
	check_owner();

	// Ruby also interrupts the loop for things that don't end this thread,
	// like signal handlers, so go back to drawing after those.
	while (!gl_win.close_requested) {
		atomic_store(&interrupted, 0);
		rb_thread_call_without_gvl(frame_loop, NULL, interrupt_loop, NULL);
		rb_thread_check_ints();
	}
	atomic_store(&interrupted, 0);

	return Qnil;
}

static void *push_item(void *data)
{
	vis_queue_push(data);
	return NULL;
}

static void interrupt_push(void *data)
{
	vis_queue_interrupt(data);
}

static void append_item(struct vis_queue_write *w, struct vis_item *item)
{
	if (!item) {
		rb_memerror();
	}

	vis_queue_append(w, item);
}

// Adds a command, or several separated by newlines, to a write.
static void append_commands(struct vis_queue_write *w, VALUE command)
{
	const char *line = RSTRING_PTR(command);
	const char *end = line + RSTRING_LEN(command);

	if (memchr(line, 0, end - line)) {
		rb_raise(rb_eArgError, "Commands can't contain null bytes");
	}

	while (line < end) {
		const char *newline = memchr(line, '\n', end - line);
		size_t length = (newline ? newline : end) - line;

		if (length >= 7 && !memcmp(line, "BINDATA", 7)) {
			rb_raise(rb_eArgError, "Use an array of points instead of BINDATA");
		}

		struct vis_item *item = vis_queue_alloc(length + 1, 0);
		append_item(w, item);
		memcpy(item->data, line, length);
		item->data[length] = '\n';

		line += length + 1;
	}

	RB_GC_GUARD(command);
}

// Adds a copy of an NArray of points to a write.
static void append_points(struct vis_queue_write *w, VALUE points)
{
	points = rb_funcall(numo_cSFloat, rb_intern("cast"), 1, points);

	if (RNARRAY_NDIM(points) != 2 || RNARRAY_SHAPE(points)[1] != 8) {
		rb_raise(rb_eArgError, "Points must have 2 dimensions, with 8 columns (x, y, z, r, g, b, a, disconnect)");
	}

	size_t count = RNARRAY_SHAPE(points)[0];
	if (count == 0) {
		return;
	}

	if (!RTEST(nary_check_contiguous(points))) {
		points = nary_dup(points);
	}

	const float *in = (const float *)(nary_get_pointer_for_read(points) + nary_get_offset(points));

	struct vis_item *item = vis_queue_alloc(0, count);
	append_item(w, item);

	struct datapoint *out = (struct datapoint *)item->data;
	for (size_t i = 0; i < count; i++, in += 8) {
		out[i] = (struct datapoint){
			.x = in[0], .y = in[1], .z = in[2],
			.r = in[3], .g = in[4], .b = in[5], .a = in[6],
			.disconnect = in[7] != 0,
		};
	}

	RB_GC_GUARD(points);
}

struct push_args {
	struct vis_queue_write w;
	struct timespec deadline;
	int keep_gvl; // For pushes that don't wait, since getting the GVL back can take a while
	VALUE items;
};

/*
 * Adds items to the queue, waiting for space without the GVL unless keep_gvl is
 * set.  Raises an error if the visualization isn't running.
 */
void push_write(struct vis_queue_write *w, int keep_gvl)
{
	if (keep_gvl) {
		vis_queue_push(w);
	}

	while (w->result == VIS_QUEUE_INTERRUPTED) {
		w->interrupted = 0;
		rb_thread_call_without_gvl(push_item, w, interrupt_push, w);
	}

	if (w->result == VIS_QUEUE_CLOSED) {
		rb_raise(rb_eRuntimeError, "Visualization was not started");
	}
}

static VALUE push_body(VALUE data)
{
	struct push_args *args = (struct push_args *)data;
	struct vis_queue_write *w = &args->w;

	for (long i = 0; i < RARRAY_LEN(args->items); i++) {
		VALUE item = RARRAY_AREF(args->items, i);

		if (RB_TYPE_P(item, T_STRING)) {
			append_commands(w, item);
		} else {
			append_points(w, item);
		}
	}

	if (w->count == 0) {
		return Qtrue;
	}

	// Waiting for space in the window's own thread would never end
	w->nowait = gl_win.opened && pthread_equal(gl_win.owner, pthread_self());

	push_write(w, args->keep_gvl);

	return w->result == VIS_QUEUE_ADDED ? Qtrue : Qfalse;
}

// Frees the items if an error or a full queue kept them from being added.
static VALUE push_ensure(VALUE data)
{
	struct push_args *args = (struct push_args *)data;

	if (args->w.result != VIS_QUEUE_ADDED) {
		vis_queue_free(args->w.first);
	}

	return Qnil;
}

/*
 * Sets deadline to the given number of seconds from now.  Returns nonzero if
 * that's right away.
 */
int set_deadline(struct timespec *deadline, VALUE timeout)
{
	struct timeval wait = rb_time_interval(timeout); // raises an error if negative

	clock_gettime(CLOCK_MONOTONIC, deadline);
	deadline->tv_sec += wait.tv_sec;
	deadline->tv_nsec += wait.tv_usec * 1000;
	if (deadline->tv_nsec >= 1000000000) {
		deadline->tv_sec++;
		deadline->tv_nsec -= 1000000000;
	}

	return wait.tv_sec == 0 && wait.tv_usec == 0;
}

/*
 * call-seq:
 *   push(*items, timeout: nil) -> true or false
 *
 * Sends commands and points to the window's thread, which handles them later,
 * in order.  Any thread can call this.  The items are added together, so items
 * from other threads can't end up between them.
 *
 * Strings are visualization commands, separated by newlines.  These are the
 * listed in vis.c, except for BINDATA.  Mistakes in commands are only printed.
 *
 * Other items are points for the scratch dataset (the DATASET n PUSH command
 * shows them).  They must be a Numo::NArray, or something Numo::SFloat.cast
 * accepts, with a row for each point, and columns for x, y, z, red, green,
 * blue, alpha, and disconnect (nonzero to start a new line).  They are copied,
 * so the array can be reused right away.
 *
 * Waits for space (without the GVL) if too much is waiting to be drawn.  If
 * +:timeout+ is given, returns false without adding anything after waiting for
 * that many seconds.  Use 0 for threads that must not wait, like audio.
 *
 * Example:
 *     FastGL.push('CLEAR', points, 'DATASET 1 PUSH')
 */
static VALUE ruby_push(int argc, VALUE *argv, __attribute__((__unused__)) VALUE self)
{
	struct push_args args = { 0 };
	VALUE options, timeout = Qundef;

	rb_scan_args(argc, argv, "*:", &args.items, &options);
	if (!NIL_P(options)) {
		rb_get_kwargs(options, (ID[]){ rb_intern("timeout") }, 0, 1, &timeout);
	}

	if (timeout != Qundef && !NIL_P(timeout)) {
		args.keep_gvl = set_deadline(&args.deadline, timeout);
		args.w.deadline = &args.deadline;
	}

	return rb_ensure(push_body, (VALUE)&args, push_ensure, (VALUE)&args);
}

/*
 * Returns the number of commands and groups of points from push that the
 * window's thread hasn't started on yet.
 */
static VALUE ruby_pending(__attribute__((__unused__)) VALUE self)
{
	return SIZET2NUM(vis_queue_count());
}

/*
 * Stops the visualization system.
 */
static VALUE ruby_vis_cleanup(__attribute__((__unused__)) VALUE self)
{
	check_owner();

	if (vis_state.datasets) {
		finish_recording();
		vis_cleanup();
	}

	return Qnil;
}

void Init_fast_gl(void)
{
	VALUE mb = rb_define_module("MB");
	VALUE vis = rb_define_module_under(mb, "Vis");
	VALUE fast_gl = rb_define_module_under(vis, "FastGL");

	rb_define_module_function(fast_gl, "create_window", ruby_create_window, 4);
	rb_define_module_function(fast_gl, "kill_window", ruby_kill_window, 0);
	rb_define_module_function(fast_gl, "open?", ruby_is_open, 0);
	rb_define_module_function(fast_gl, "raise_window", ruby_raise_window, 0);
	rb_define_module_function(fast_gl, "lower_window", ruby_lower_window, 0);
	rb_define_module_function(fast_gl, "set_borderless", ruby_set_borderless, 1);
	rb_define_module_function(fast_gl, "init_gl", ruby_init_gl, 2);
	rb_define_module_function(fast_gl, "swap_buffers_sync", ruby_swap_buffers_sync, 0);
	rb_define_module_function(fast_gl, "handle_events", ruby_handle_events, 0);
	rb_define_module_function(fast_gl, "clear", ruby_clear, 0);

	rb_define_module_function(fast_gl, "vis_init", ruby_vis_init, 0);
	rb_define_module_function(fast_gl, "vis_draw", ruby_vis_draw, 0);
	rb_define_module_function(fast_gl, "vis_loop", ruby_vis_loop, 0);
	rb_define_module_function(fast_gl, "push", ruby_push, -1);
	rb_define_module_function(fast_gl, "pending", ruby_pending, 0);
	rb_define_module_function(fast_gl, "state", ruby_state, -1);
	rb_define_module_function(fast_gl, "vis_cleanup", ruby_vis_cleanup, 0);

	RB_GC_GUARD(fast_gl); // TODO: remove when fast_gl is used
}
