/*
 * MB::Vis::FastGL: OpenGL window creation code.
 *
 * Copied from a personal project called glhtui, which in turn was loosely
 * based on the glx OpenGL initialization code from the Neon-Helium game
 * development tutorials.
 */

#include <ruby.h>

#include <GL/gl.h>
#include <X11/Xatom.h>

gl_window gl_win; 		/* Window description */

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

/* This function is called when our window is resized */
void window_resized(int x, int y, unsigned int width, unsigned int height)
{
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

	/* Reset the viewport and perspective transformation */
	glViewport(0, 0, width, height);
	glMatrixMode(GL_PROJECTION);
	glLoadIdentity();
	gluPerspective(60.0, (GLfloat)width / (GLfloat)height, 0.1, 100.0);
	glMatrixMode(GL_MODELVIEW);

	xres = width;
	yres = height;
	aspect = (float)width / (float)height;
}

// FIXME: this doesn't always work with kwin (but sometimes it does; maybe newer version fixed it?)
void raise_window(void)
{
	INFO_OUT("Bringing window to foreground.\n");

	XSetInputFocus(gl_win.dpy, gl_win.win, RevertToPointerRoot, CurrentTime);
	XRaiseWindow(gl_win.dpy, gl_win.win);
}

void lower_window(void)
{
	XLowerWindow(gl_win.dpy, gl_win.win);
}

void set_borderless(int borderless)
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

	XSendEvent(gl_win.dpy, DefaultRootWindow(gl_win.dpy), False, SubstructureNotifyMask, &event);
	XFlush(gl_win.dpy);

	gl_win.fs = !!fullscreen;
}

/* OpenGL initialization function */
void init_gl(int enable_srgb)
{
	if (enable_srgb) {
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

	glXSwapIntervalSGI(vsync ? 1 : 0);
	
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	swap_buffers_sync();
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	swap_buffers_sync();

	int clip_planes;
	glGetIntegerv(GL_MAX_CLIP_PLANES, &clip_planes);
	printf("OpenGL supports %d clip planes\n", clip_planes);

	check_gl_errors("Init");
}


void release_context()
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

void restore_resolution()
{
	/* Return to the original desktop resolution */
	if(gl_win.change_mode)
	{
		XF86VidModeSwitchToMode(gl_win.dpy, gl_win.screen, &gl_win.desk_mode);
		XF86VidModeSetViewPort(gl_win.dpy, gl_win.screen, 0, 0);
	}
}

void close_display()
{
	XCloseDisplay(gl_win.dpy);
}

/* This function cleans up after our program */
void kill_window()
{
	/* Clear the display */
	glClear(GL_COLOR_BUFFER_BIT);
	swap_buffers_sync();
	glClear(GL_COLOR_BUFFER_BIT);
	swap_buffers_sync();
	
	release_context();
	restore_resolution();
	close_display();
	memset(&gl_win, 0, sizeof(gl_window));
}

/* This function creates the GLX window */
int create_window(char *title, unsigned int *width, unsigned int *height, int change_mode, int fullscreen)
{
	XVisualInfo *vi;
	int dpy_x = 0, dpy_y = 0, dpy_width = *width, dpy_height = *height;
	int i;
	int glx_major_version, glx_minor_version;
	int vid_mode_major_version, vid_mode_minor_version;
	XF86VidModeModeInfo **modes = NULL;
	int mode_num;
	int best_mode = 0;
	int compromise = 100;
	Window win_dummy;
	unsigned int border_dummy;
	
	XClassHint class_hint;

	/* Single buffered visual attributes list */
	int attr_list_sgl[] = {
		GLX_RGBA, 
		GLX_RED_SIZE, 8,
		GLX_GREEN_SIZE, 8,
		GLX_BLUE_SIZE, 8,
		GLX_ALPHA_SIZE, 8,
		GLX_DEPTH_SIZE, 16,
		GLX_SAMPLE_BUFFERS, 1,
		GLX_SAMPLES, 16,
		None
	};

	/* Double buffered visual attributes list */
	int attr_list_dbl[] = {
		GLX_RGBA, 
		GLX_DOUBLEBUFFER,
		GLX_RED_SIZE, 8,
		GLX_GREEN_SIZE, 8,
		GLX_BLUE_SIZE, 8,
		GLX_ALPHA_SIZE, 8,
		GLX_DEPTH_SIZE, 16,
		GLX_SAMPLE_BUFFERS, 1,
		GLX_SAMPLES, 16,
		None
	};

	DEBUG_OUT("Asking for %ix%i %s called %s\n", *width, *height, fullscreen ? "fullscreen mode" : "window", title);


	if(!(gl_win.dpy = XOpenDisplay(NULL))) {
		ERROR_OUT("Unable to open X display\n");
		return -1;
	}
	gl_win.screen = DefaultScreen(gl_win.dpy);

	XF86VidModeQueryVersion(gl_win.dpy, &vid_mode_major_version, &vid_mode_minor_version);
	DEBUG_OUT("XF86VidMode Extension Version %d.%d\n", vid_mode_major_version, vid_mode_minor_version);
	XF86VidModeGetAllModeLines(gl_win.dpy, gl_win.screen, &mode_num, &modes);

	/* Save the desktop resolution */
	gl_win.desk_mode = *modes[0];

	refresh = (float)modes[0]->dotclock * 1000.0 / (float)(modes[0]->vtotal * modes[0]->htotal);
	gl_win.refresh = refresh;
	INFO_OUT("Current refresh rate is %.4fHz\n", refresh);

	gl_win.change_mode = !!change_mode;

	if (change_mode) {
		/* Keep the desktop resolution if it matches */
		if(modes[0]->hdisplay == *width && modes[0]->vdisplay == *height && 
				refresh < target_refresh + target_refresh_range && 
				refresh > target_refresh - target_refresh_range) {
			best_mode = 0;
		} else {
			/* Look for a matching mode */
			for(i = 0, best_mode = 0; i < mode_num; i++)
			{
				float mode_refresh = (float)modes[i]->dotclock * 1000.0 / (float)(modes[i]->vtotal * modes[i]->htotal);

				if((modes[i]->hdisplay == *width) && (modes[i]->vdisplay == *height) && mode_refresh < target_refresh + target_refresh_range && mode_refresh > target_refresh - target_refresh_range)
				{
					/* Exact match found */
					best_mode = i;
					compromise = 0;
					break;
				} else if((modes[i]->hdisplay == *width) && (modes[i]->vdisplay > *height) && (compromise >= 1)) {
					/* Approximate match found - height is larger than wanted */
					best_mode = i;
					compromise = 1;
				} else if((modes[i]->hdisplay == *width) && (compromise >= 2)) {
					/* If a large enough mode cannot be found, at least try for width */
					best_mode = i;
					compromise = 2;
				} else if((modes[i]->hdisplay > *width) && (modes[i]->vdisplay > *height)
						&& (modes[i]->hdisplay < modes[0]->hdisplay)
						&& (compromise >= 3)) {
					/* Find the smallest mode that's bigger than the mode requested,
					 * but smaller than the desktop mode */
					best_mode = i;
					compromise = 3;
				}
			}
		}
	} else {
		dpy_x = 0;
		dpy_y = 0;
		dpy_width = gl_win.desk_mode.hdisplay;
		dpy_height = gl_win.desk_mode.vdisplay;
	}

	if((vi = glXChooseVisual(gl_win.dpy, gl_win.screen, attr_list_dbl)) == NULL)
	{
		ERROR_OUT2("Could not choose double buffered visual.  Trying single buffered.\n");
		if((vi = glXChooseVisual(gl_win.dpy, gl_win.screen, attr_list_sgl)) == NULL) {
			ERROR_OUT2("Could not create OpenGL visual.\n");
			XFree(modes);
			return -1;
		}
	}/* else {
		printf("Got double buffered visual\n");
	}*/
	
	glXQueryVersion(gl_win.dpy, &glx_major_version, &glx_minor_version);
	DEBUG_OUT("glX Version %d.%d\n", glx_major_version, glx_minor_version);

	/* printf("Creating rendering context\n"); */
	if(!(gl_win.ctx = glXCreateContext(gl_win.dpy, vi, 0, True))) {
		ERROR_OUT2("Could not create rendering context.\n");
		XFree(modes);
		XFree(vi);
		return -1;
	}

	/* printf("Creating colormap\n"); */
	gl_win.attr.colormap = XCreateColormap(gl_win.dpy, RootWindow(gl_win.dpy, vi->screen), vi->visual, AllocNone);
	gl_win.attr.border_pixel = 0;

	if(gl_win.change_mode) {
		/* Create a full screen window */
		/* If an exact mode wasn't found, scale and move visual accordingly */
		switch(compromise) {
			default:
			case 0:
				dpy_width = modes[best_mode]->hdisplay;
				dpy_height = modes[best_mode]->vdisplay;
				dpy_x = 0;
				dpy_y = 0;
				break;
			case 1:
			case 2:
				/* TODO: better handle the second compromise case */
				dpy_width = modes[best_mode]->hdisplay;
				dpy_height = *height;
				dpy_x = 0;
				dpy_y = (modes[best_mode]->vdisplay - *height) / 2;
				break;
			case 3:
				dpy_width = *width;
				dpy_height = *height;
				dpy_x = (modes[best_mode]->hdisplay - *width) / 2;
				dpy_y = (modes[best_mode]->vdisplay - *height) / 2;
		}
		*width = dpy_width;
		*height = dpy_height;
		gl_win.x = dpy_x;
		gl_win.y = dpy_y;
		
		refresh = (float)modes[best_mode]->dotclock * 1000.0 / (float)(modes[best_mode]->vtotal * modes[best_mode]->htotal);
		gl_win.refresh = refresh;
		DEBUG_OUT("Resolution %dx%d, offset %dx%d\n", dpy_width, dpy_height, dpy_x, dpy_y);
		if(best_mode != 0) {
			/* Only switch if best mode isn't desktop mode */
			INFO_OUT("Switching video mode\n");
			XF86VidModeSwitchToMode(gl_win.dpy, gl_win.screen, modes[best_mode]);
		}
		XF86VidModeSetViewPort(gl_win.dpy, gl_win.screen, 0, 0);
	}

	if (fullscreen && gl_win.change_mode) {
		gl_win.attr.override_redirect = True;
	}

	DEBUG_OUT("Creating window\n");

	gl_win.attr.event_mask = ExposureMask | KeyPressMask | KeyReleaseMask | PointerMotionMask |
		ButtonPressMask | ButtonReleaseMask | StructureNotifyMask | SubstructureRedirectMask;

	gl_win.win = XCreateWindow(gl_win.dpy, RootWindow(gl_win.dpy, vi->screen),
			0, 0, *width, *height, 0,
			vi->depth, InputOutput, vi->visual,
			CWBorderPixel | CWColormap | CWEventMask | CWOverrideRedirect,
			&gl_win.attr);

	XSetStandardProperties(gl_win.dpy, gl_win.win, title, title, None, NULL, 0, NULL);
		
	if (gl_win.change_mode) {
		XWarpPointer(gl_win.dpy, None, gl_win.win, 0, 0, 0, 0, 32, 32);
		XGrabKeyboard(gl_win.dpy, gl_win.win, True, GrabModeAsync, GrabModeAsync, CurrentTime);
		XGrabPointer(gl_win.dpy, gl_win.win, True,
				ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
				GrabModeAsync, GrabModeAsync,
				gl_win.win, None, CurrentTime);
	}

	XFree(modes);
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

	class_hint.res_name = "glhtui";
	class_hint.res_class = "glhtui";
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

	return 0;
}

void disable_resizing(void)
{
	gl_win.resizing_disabled = 1;

	XSizeHints hints = {
		.flags = PMinSize | PMaxSize | PBaseSize,
		.min_width = gl_win.width,
		.min_height = gl_win.height,
		.max_width = gl_win.width,
		.max_height = gl_win.height,
		.base_width = gl_win.width,
		.base_height = gl_win.height,
	};

	// Tell the window manager to prevent resizing
	XSetWMNormalHints(gl_win.dpy, gl_win.win, &hints);

	// Ignore resizing events if they do happen, so our display buffer
	// (hopefully) remains the same size e.g. for recording
	gl_win.attr.event_mask &= ~StructureNotifyMask;
	gl_win.attr.event_mask |= ResizeRedirectMask;
	XChangeWindowAttributes(gl_win.dpy, gl_win.win, CWEventMask, &gl_win.attr);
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

/* Check for needed features for vsync */
#if GLX_SGI_video_sync != 1
#error "GLX_SGI_video_sync OpenGL extension is required"
#endif /* GLX_SGI_video_sync */

void swap_buffers()
{
	glXSwapBuffers(gl_win.dpy, gl_win.win);
}

static unsigned int tcount = 0;	/* Vertical retrace counter */

/* Return value: number of refreshes since last swap
 * skip: number of traces to skip before swapping
 */
int swap_buffers_sync(void)
{
	unsigned int tcount2 = tcount; /* vertical retrace counter */
	unsigned int diff;

	//glXWaitVideoSyncSGI(1, 0, &tcount2);
	glXSwapBuffers(gl_win.dpy, gl_win.win);
	//glFinish(); // FIXME: this busy-waits using 100%CPU
	glXGetVideoSyncSGI(&tcount2);

	diff = tcount2 - tcount;
	tcount = tcount2;
	
	return diff;
}

/*
 * Prints and clears all pending OpenGL errors to stderr, prefixed with the
 * given message.
 */
void check_gl_errors(char *msg)
{
	GLenum error;
	while((error = glGetError()) != GL_NO_ERROR) {
		ERROR_OUT("%s: OpenGL error: 0x%04x (%s)\n", msg, error, gluErrorString(error));
	}
}

void Init_fast_gl(void)
{
	VALUE mb = rb_define_module("MB");
	VALUE vis = rb_define_module_under(mb, "Vis");
	VALUE fast_gl = rb_define_module_under(vis, "FastGL");

	RB_GC_GUARD(fast_gl); // TODO: remove when fast_gl is used
}
