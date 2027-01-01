/*
 * Opens a window using X11 and GLX.
 *
 * Copied from a personal project called glhtui, which in turn was loosely
 * based on the glx OpenGL initialization code from the Neon-Helium game
 * development tutorials.
 */
#include "fast_gl.h"
#include "nlutils.h"

#define GLX_GLXEXT_PROTOTYPES
#include <GL/glx.h>
#include <GL/glxext.h>
#include <X11/Xatom.h>
#include <X11/extensions/Xrandr.h>
#include <X11/keysym.h>
#include <unistd.h>

/* Check for needed features for vsync */
#if GLX_SGI_video_sync != 1
#error "GLX_SGI_video_sync OpenGL extension is required"
#endif /* GLX_SGI_video_sync */

// How long to wait before checking the refresh rate again while the window moves
#define REFRESH_CHECK_SECONDS 0.5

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

// TODO: allow multiple windows
static struct {
	Display *dpy;
	int screen;
	Window win;
	GLXContext ctx;
	XSetWindowAttributes attr;

	// The latest size, even if gl_win.resizing_disabled is set
	unsigned int width, height;

	// Whether the window moved since the refresh rate was checked
	int moved;
	struct timespec refresh_time;

	unsigned int refresh_count; // From the last swap
} x11;

// X errors on the window's display.  Xlib ends the process for these by default.
#define MAX_X_ERRORS_PRINTED 20
static unsigned int x_error_count;
static char x_error_text[160]; // The first error since the window started opening
static XErrorHandler previous_x_handler;

static int handle_x_error(Display *dpy, XErrorEvent *event)
{
	// Xlib only has one handler for the whole process, so leave errors from
	// other libraries' displays to them.
	if (dpy != x11.dpy) {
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

static void release_context(void)
{
	/* Release our rendering context */
	if(x11.ctx)
	{
		if(!glXMakeCurrent(x11.dpy, None, NULL))
		{
			ERROR_OUT2("Could not release drawing context.\n");
		}
		glXDestroyContext(x11.dpy, x11.ctx);
		x11.ctx = NULL;
	}
}

// Releases everything from open_window, even if it only got part of the way.
static void close_display(void)
{
	release_context();
	XCloseDisplay(x11.dpy);
	restore_x_errors();
	memset(&x11, 0, sizeof(x11));
}

void window_close(void)
{
	close_display();
	memset(&gl_win, 0, sizeof(gl_win));
}

// FIXME: this doesn't always work with kwin (but sometimes it does; maybe newer version fixed it?)
void window_raise(void)
{
	INFO_OUT("Bringing window to foreground.\n");

	XSetInputFocus(x11.dpy, x11.win, RevertToPointerRoot, CurrentTime);
	XRaiseWindow(x11.dpy, x11.win);
	XFlush(x11.dpy);
}

void window_lower(void)
{
	XLowerWindow(x11.dpy, x11.win);
	XFlush(x11.dpy);
}

void window_set_borderless(int borderless)
{
	if (gl_win.resizing_disabled) {
		WARNING_OUT("Not setting borderless because resizing is disabled.\n");
		return;
	}

	INFO_OUT("Setting borderless to %s\n", borderless ? "no border" : "with border");

	// Set borderless windows
	// 2 is decorations bit, so decorations being 1 or 0 will set or clear decorations
	Atom motif = XInternAtom(x11.dpy, "_MOTIF_WM_HINTS", False);
	XChangeProperty(
			x11.dpy,
			x11.win,
			motif,
			motif,
			32,
			PropModeReplace,
			(unsigned char *)&(struct motif_hints){ .flags = 2, .decorations = !borderless },
			sizeof(struct motif_hints) / sizeof(long)
			);
	XFlush(x11.dpy);

	// TODO: preserve internal dimensions by getting window frame size and subtracting/adding
}

// See https://specifications.freedesktop.org/wm-spec/wm-spec-latest.html#idm46035372536800
// See https://stackoverflow.com/questions/4345224/x11-xlib-window-always-on-top
void window_set_fullscreen(int fullscreen)
{
	if (gl_win.resizing_disabled) {
		WARNING_OUT("Not setting fullscreen because resizing is disabled.\n");
		return;
	}

	INFO_OUT("Setting fullscreen to %d\n", fullscreen);

	Atom wm_fullscreen = XInternAtom(x11.dpy, "_NET_WM_STATE_FULLSCREEN", True);
	Atom wm_state = XInternAtom(x11.dpy, "_NET_WM_STATE", True);
	XEvent event = {
		.xclient = {
			.type = ClientMessage,
			.display = x11.dpy,
			.window = x11.win,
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

	XSendEvent(x11.dpy, DefaultRootWindow(x11.dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &event);
	XFlush(x11.dpy);

	gl_win.fs = !!fullscreen;
}

/*
 * Shows what was drawn, during the next display refresh if vsync is on.  Returns
 * the number of refreshes since the last call.
 */
int window_swap(void)
{
	unsigned int count = x11.refresh_count;

	glXSwapBuffers(x11.dpy, x11.win);
	glXGetVideoSyncSGI(&count);

	int elapsed = count - x11.refresh_count;
	x11.refresh_count = count;

	return elapsed;
}

// Turns vsync on or off, if the driver allows it.  Calling glXSwapIntervalSGI
// without driver support causes an X error, which ends the process.
static void set_vsync(int enable)
{
	const char *extensions = glXQueryExtensionsString(x11.dpy, x11.screen);

	if (!extensions || !gluCheckExtension((const GLubyte *)"GLX_SGI_swap_control", (const GLubyte *)extensions)) {
		WARNING_OUT("Can't control vsync; GLX_SGI_swap_control is not supported.\n");
		return;
	}

	glXSwapIntervalSGI(enable ? 1 : 0);
}

// Uses the latest size of the window, if that's allowed right now.
static void apply_size(void)
{
	if (gl_win.resizing_disabled || (x11.width == gl_win.width && x11.height == gl_win.height)) {
		return;
	}

	INFO_OUT("Window resized: w=%u, h=%u\n", x11.width, x11.height);

	gl_win.width = x11.width;
	gl_win.height = x11.height;
	gl_win.aspect = (float)x11.width / x11.height;
	gl_win.needs_redraw = 1;
}

// Keeps the window at its current size, e.g. while recording.
void window_disable_resizing(void)
{
	gl_win.resizing_disabled = 1;

	XSizeHints hints = {
		.flags = PMinSize | PMaxSize,
		.min_width = gl_win.width,
		.min_height = gl_win.height,
		.max_width = gl_win.width,
		.max_height = gl_win.height,
	};

	XSetWMNormalHints(x11.dpy, x11.win, &hints);
}

void window_enable_resizing(void)
{
	gl_win.resizing_disabled = 0;
	apply_size();

	XSizeHints hints = {
		.flags = PMinSize,
		.min_width = 100,
		.min_height = 100,
	};

	XSetWMNormalHints(x11.dpy, x11.win, &hints);

	x11.attr.event_mask |= StructureNotifyMask;
	x11.attr.event_mask &= ~ResizeRedirectMask;
	XChangeWindowAttributes(x11.dpy, x11.win, CWEventMask, &x11.attr);
}

// Returns nonzero on error; call close_display after that if x11.dpy is set.
static int open_window(const char *title, unsigned int width, unsigned int height, int fullscreen)
{
	XVisualInfo *vi;
	int glx_major_version, glx_minor_version;
	Window root;
	int x, y;
	unsigned int border, depth;

	DEBUG_OUT("Asking for %ix%i %s called %s\n", width, height, fullscreen ? "fullscreen mode" : "window", title);

	if(!(x11.dpy = XOpenDisplay(NULL))) {
		ERROR_OUT("Unable to open X display\n");
		return -1;
	}
	catch_x_errors();
	x11.screen = DefaultScreen(x11.dpy);

	if((vi = choose_visual(x11.dpy, x11.screen, 1)) == NULL)
	{
		ERROR_OUT2("Could not choose double buffered visual.  Trying single buffered.\n");
		if((vi = choose_visual(x11.dpy, x11.screen, 0)) == NULL) {
			ERROR_OUT2("Could not create OpenGL visual.\n");
			return -1;
		}
	}

	glXQueryVersion(x11.dpy, &glx_major_version, &glx_minor_version);
	DEBUG_OUT("glX Version %d.%d\n", glx_major_version, glx_minor_version);

	if(!(x11.ctx = glXCreateContext(x11.dpy, vi, 0, True))) {
		ERROR_OUT2("Could not create rendering context.\n");
		XFree(vi);
		return -1;
	}

	x11.attr.colormap = XCreateColormap(x11.dpy, RootWindow(x11.dpy, vi->screen), vi->visual, AllocNone);
	x11.attr.border_pixel = 0;

	DEBUG_OUT("Creating window\n");

	x11.attr.event_mask = ExposureMask | KeyPressMask | KeyReleaseMask | PointerMotionMask |
		ButtonPressMask | ButtonReleaseMask | StructureNotifyMask;

	x11.win = XCreateWindow(x11.dpy, RootWindow(x11.dpy, vi->screen),
			0, 0, width, height, 0,
			vi->depth, InputOutput, vi->visual,
			CWBorderPixel | CWColormap | CWEventMask,
			&x11.attr);

	XSetStandardProperties(x11.dpy, x11.win, title, title, None, NULL, 0, NULL);

	XFree(vi);

	// Ask for window close notifications
	Atom wm_delete = XInternAtom(x11.dpy, "WM_DELETE_WINDOW", True);
	XSetWMProtocols(x11.dpy, x11.win, &wm_delete, 1);

	// Set the PID so the window can be found by PID and vice versa
	Atom wm_pid = XInternAtom(x11.dpy, "_NET_WM_PID", False);
	Atom prop_cardinal = XInternAtom(x11.dpy, "CARDINAL", True);
	XChangeProperty(
			x11.dpy,
			x11.win,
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
			x11.dpy,
			x11.win,
			XA_WM_CLIENT_MACHINE,
			XA_STRING,
			8,
			PropModeReplace,
			(unsigned char *)hostname,
			strlen(hostname)
			);

	XSetClassHint(x11.dpy, x11.win, &(XClassHint){ .res_name = (char *)title, .res_class = (char *)title });

	XMapRaised(x11.dpy, x11.win);

	window_enable_resizing();
	window_set_fullscreen(fullscreen);

	// Connect the rendering context to the window
	if (!glXMakeCurrent(x11.dpy, x11.win, x11.ctx)) {
		ERROR_OUT2("Could not use rendering context.\n");
		return -1;
	}
	if(!glXIsDirect(x11.dpy, x11.ctx)) {
		WARNING_OUT("DRI (Direct Rendering) not detected.  Check for the necessary libraries.\n");
	}

	XGetGeometry(x11.dpy, x11.win, &root, &x, &y, &x11.width, &x11.height, &border, &depth);
	apply_size();

	// The window manager may still move the window to another monitor after this
	gl_win.refresh = get_refresh_rate(x11.dpy, x11.win);
	INFO_OUT("Current refresh rate is %.4fHz\n", gl_win.refresh);

	// Wait for any errors from the requests above
	XSync(x11.dpy, False);
	if (x_error_count) {
		return -1;
	}

	gl_win.owner = pthread_self();
	gl_win.opened = 1;

	return 0;
}

/*
 * Opens the window and an OpenGL context, which belong to this thread.  Returns
 * nonzero on error (see window_error).
 */
int window_open(const char *title, unsigned int width, unsigned int height, int fullscreen, int vsync)
{
	x_error_text[0] = 0;

	if (open_window(title, width, height, fullscreen)) {
		if (x11.dpy) {
			close_display();
		}
		memset(&gl_win, 0, sizeof(gl_win));
		return -1;
	}

	set_vsync(vsync);

	return 0;
}

// Returns the X error that kept the window from opening, or an empty string.
const char *window_error(void)
{
	return x_error_text;
}

static int input_key(XKeyEvent *event)
{
	KeySym key = XLookupKeysym(event, 0);

	if (key >= XK_F1 && key <= XK_F12) {
		return KEY_F1 + (key - XK_F1);
	}

	switch (key) {
		case XK_Escape: return KEY_ESCAPE;
		case XK_Return: return KEY_ENTER;
		case XK_Home: return KEY_HOME;
		case XK_End: return KEY_END;
	}

	// X11 uses the character codes from Latin-1
	return key < 0x100 ? (int)key : KEY_OTHER;
}

static void send_input(enum input_type type, int key, int button, int x, int y, unsigned int state)
{
	handle_input(&(struct input_event){
		.type = type,
		.key = key,
		.button = button,
		.x = x,
		.y = y,
		.shift = !!(state & ShiftMask),
		.control = !!(state & ControlMask),
		.alt = !!(state & Mod1Mask),
	});
}

static void process_event(XEvent *event)
{
	switch (event->type) {
		case KeyPress:
			send_input(INPUT_KEY, input_key(&event->xkey), 0, event->xkey.x, event->xkey.y, event->xkey.state);
			break;

		case ButtonPress:
			send_input(INPUT_BUTTON_DOWN, 0, event->xbutton.button, event->xbutton.x, event->xbutton.y, event->xbutton.state);
			break;

		case ButtonRelease:
			send_input(INPUT_BUTTON_UP, 0, event->xbutton.button, event->xbutton.x, event->xbutton.y, event->xbutton.state);
			break;

		case MotionNotify:
			send_input(INPUT_MOTION, 0, 0, event->xmotion.x, event->xmotion.y, event->xmotion.state);
			break;

		case ConfigureNotify:
			// Moved or resized.  There can be a lot of these, so window_poll
			// only uses the last one.
			x11.width = MAX_NUM(1, event->xconfigure.width);
			x11.height = MAX_NUM(1, event->xconfigure.height);
			x11.moved = 1;
			break;

		case Expose:
			gl_win.needs_redraw = 1;
			break;

		case MappingNotify:
			XRefreshKeyboardMapping(&event->xmapping);
			break;

		case ClientMessage:
			if (event->xclient.message_type == XInternAtom(x11.dpy, "WM_PROTOCOLS", False) &&
					(Atom)event->xclient.data.l[0] == XInternAtom(x11.dpy, "WM_DELETE_WINDOW", False)) {
				INFO_OUT("Window manager close event received\n");
				gl_win.close_requested = 1;
			}
			break;

		case DestroyNotify:
			// Another program destroyed the window
			gl_win.close_requested = 1;
			break;
	}
}

// The window might be on a monitor with a different refresh rate after it moves.
// This asks the X server several questions, so don't do it for every event.
static void update_refresh_rate(void)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);

	double elapsed = (now.tv_sec - x11.refresh_time.tv_sec) + (now.tv_nsec - x11.refresh_time.tv_nsec) * 1e-9;
	if (!x11.moved || elapsed < REFRESH_CHECK_SECONDS) {
		return;
	}

	x11.moved = 0;
	x11.refresh_time = now;

	float refresh = get_refresh_rate(x11.dpy, x11.win);
	if (refresh != gl_win.refresh) {
		gl_win.refresh = refresh;
		INFO_OUT("The refresh rate is now %.4fHz\n", refresh);
	}
}

// Handles everything that has happened to the window since the last call.
void window_poll(void)
{
	while (XPending(x11.dpy) > 0) {
		XEvent event;
		XNextEvent(x11.dpy, &event);
		process_event(&event);
	}

	apply_size();
	update_refresh_rate();
}
