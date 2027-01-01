/*
 * MB::Vis::FastGL: displays visualizations in an OpenGL window.
 *
 * Only one window may exist per instance of the program.
 */
#include "fast_gl.h"
#include "vis.h"

#include <ruby/thread.h>

// The X protocol uses 16 bits for sizes, and some servers treat them as signed
#define MAX_WINDOW_SIZE 32767

gl_window gl_win;
atomic_int verbose;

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

// Sets OpenGL options that never change.  Returns nonzero on error.
static int init_gl(void)
{
	glEnable(GL_FRAMEBUFFER_SRGB);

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

	// Show the background while everything else is starting
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	window_swap();

	int clip_planes;
	glGetIntegerv(GL_MAX_CLIP_PLANES, &clip_planes);
	INFO_OUT("OpenGL supports %d clip planes\n", clip_planes);

	return check_gl_errors("Init");
}

// Raises an error if there is no window, or if it belongs to another thread.
static void require_window(const char *action)
{
	if (!gl_win.opened) {
		rb_raise(rb_eRuntimeError, "Cannot %s; there is no window", action);
	}

	if (!pthread_equal(gl_win.owner, pthread_self())) {
		rb_raise(rb_eThreadError, "Cannot %s; the window can only be used by the thread that opened it", action);
	}
}

/*
 * Creates a window, and sets up OpenGL.  Only the thread that calls this can use
 * the window.
 */
static VALUE ruby_create_window(__attribute__((__unused__)) VALUE self, VALUE title, VALUE width, VALUE height, VALUE fullscreen)
{
	char *c_title = StringValueCStr(title); // raises an error for null bytes
	int c_width = NUM2INT(width);
	int c_height = NUM2INT(height);

	if (c_width < 1 || c_width > MAX_WINDOW_SIZE || c_height < 1 || c_height > MAX_WINDOW_SIZE) {
		rb_raise(rb_eArgError, "Window size must be from 1x1 to %dx%d (got %dx%d)",
				MAX_WINDOW_SIZE, MAX_WINDOW_SIZE, c_width, c_height);
	}

	if (gl_win.opened) {
		rb_raise(rb_eRuntimeError, "The application window already exists");
	}

#ifdef HAVE_RB_THREAD_LOCK_NATIVE_THREAD
	// Ruby can move its threads between native threads (RUBY_MN_THREADS=1),
	// but OpenGL contexts belong to a native thread.
	rb_thread_lock_native_thread();
#endif

	if (window_open(c_title, c_width, c_height, RTEST(fullscreen), 1)) {
		rb_raise(rb_eRuntimeError, "Unable to create the application window%s%s",
				window_error()[0] ? ": " : "", window_error());
	}

	if (init_gl()) {
		window_close();
		rb_raise(rb_eRuntimeError, "Unable to initialize OpenGL");
	}

	RB_GC_GUARD(title);

	return Qnil;
}

// Does nothing if the visualization wasn't started.
static void stop_visualization(void)
{
	if (vis_state.datasets) {
		finish_recording();
		vis_cleanup();
	}
}

static VALUE ruby_kill_window(__attribute__((__unused__)) VALUE self)
{
	require_window("close the window");
	stop_visualization(); // This uses OpenGL, so it can't outlive the window
	window_close();
	return Qnil;
}

// Returns true if the window has been opened and not closed.
static VALUE ruby_is_open(__attribute__((__unused__)) VALUE self)
{
	return gl_win.opened ? Qtrue : Qfalse;
}

static VALUE ruby_raise_window(__attribute__((__unused__)) VALUE self)
{
	require_window("raise the window");
	window_raise();
	return Qnil;
}

static VALUE ruby_lower_window(__attribute__((__unused__)) VALUE self)
{
	require_window("lower the window");
	window_lower();
	return Qnil;
}

static VALUE ruby_set_borderless(__attribute__((__unused__)) VALUE self, VALUE borderless)
{
	require_window("change the window's border");
	window_set_borderless(RTEST(borderless));
	return Qnil;
}

/*
 * Swaps the front and back buffers during the next display refresh cycle.
 * Returns the number of elapsed refresh cycles since the last swap.
 */
static VALUE ruby_swap_buffers_sync(__attribute__((__unused__)) VALUE self)
{
	require_window("swap buffers");
	return INT2FIX(window_swap());
}

/*
 * Handles pending window events (e.g. resizing, keyboard, mouse).  Returns
 * false if the user asked to close the window, true otherwise.
 */
static VALUE ruby_handle_events(__attribute__((__unused__)) VALUE self)
{
	require_window("handle events");
	window_poll();
	return gl_win.close_requested ? Qfalse : Qtrue;
}

static VALUE ruby_clear(__attribute__((__unused__)) VALUE self)
{
	require_window("clear the window");
	glClear(GL_DEPTH_BUFFER_BIT | GL_COLOR_BUFFER_BIT);
	return Qnil;
}

/*
 * Starts the visualization system, which accepts commands from push.
 */
static VALUE ruby_vis_init(__attribute__((__unused__)) VALUE self)
{
	require_window("start the visualization");

	if (vis_state.datasets) {
		rb_raise(rb_eRuntimeError, "Visualization was already started");
	}

	if (vis_init()) {
		rb_raise(rb_eRuntimeError, "Unable to start visualization");
	}

	return Qnil;
}

static void draw(void)
{
	if (gl_win.needs_redraw) {
		glViewport(0, 0, gl_win.width, gl_win.height);
		gl_win.needs_redraw = 0;
	}

	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	vis_draw();
}

// Runs pending commands and draws one frame.
static void draw_frame(void)
{
	vis_update();
	draw();
	capture_frame();
}

// Draws the window again if it lost its contents, e.g. after resizing, for use
// while waiting for the next frame.  This includes any changes that were already
// made for the next frame.
void redraw_if_needed(void)
{
	if (gl_win.needs_redraw) {
		draw();
		window_swap();
	}
}

/*
 * Runs pending commands and draws one frame.  Does not swap
 * buffers.
 */
static VALUE ruby_vis_draw(__attribute__((__unused__)) VALUE self)
{
	require_window("draw");
	if (!vis_state.datasets) {
		rb_raise(rb_eRuntimeError, "Cannot draw; visualization was not started");
	}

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
		window_poll();
		if (gl_win.close_requested) {
			break;
		}

		draw_frame();
		window_swap();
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
	require_window("draw");
	if (!vis_state.datasets) {
		rb_raise(rb_eRuntimeError, "Cannot draw; visualization was not started");
	}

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

/*
 * Stops the visualization system.
 */
static VALUE ruby_vis_cleanup(__attribute__((__unused__)) VALUE self)
{
	if (vis_state.datasets) {
		require_window("stop the visualization");
		stop_visualization();
	}

	return Qnil;
}

/*
 * Sets whether to print details about what the window is doing.  Errors,
 * warnings, and anything that was asked for (like debugging info) are always
 * printed.  This is off unless the MB_VIS_VERBOSE environment variable is 1.
 */
static VALUE ruby_set_verbose(__attribute__((__unused__)) VALUE self, VALUE value)
{
	atomic_store(&verbose, RTEST(value));
	return value;
}

static VALUE ruby_is_verbose(__attribute__((__unused__)) VALUE self)
{
	return atomic_load(&verbose) ? Qtrue : Qfalse;
}

void Init_fast_gl(void)
{
	vis_init_changes();

	const char *verbose_env = getenv("MB_VIS_VERBOSE");
	atomic_store(&verbose, verbose_env && !strcmp(verbose_env, "1"));

	VALUE mb = rb_define_module("MB");
	VALUE vis = rb_define_module_under(mb, "Vis");
	VALUE fast_gl = rb_define_module_under(vis, "FastGL");

	rb_define_module_function(fast_gl, "create_window", ruby_create_window, 4);
	rb_define_module_function(fast_gl, "kill_window", ruby_kill_window, 0);
	rb_define_module_function(fast_gl, "open?", ruby_is_open, 0);
	rb_define_module_function(fast_gl, "raise_window", ruby_raise_window, 0);
	rb_define_module_function(fast_gl, "lower_window", ruby_lower_window, 0);
	rb_define_module_function(fast_gl, "set_borderless", ruby_set_borderless, 1);
	rb_define_module_function(fast_gl, "swap_buffers_sync", ruby_swap_buffers_sync, 0);
	rb_define_module_function(fast_gl, "handle_events", ruby_handle_events, 0);
	rb_define_module_function(fast_gl, "clear", ruby_clear, 0);
	rb_define_module_function(fast_gl, "verbose=", ruby_set_verbose, 1);
	rb_define_module_function(fast_gl, "verbose?", ruby_is_verbose, 0);

	rb_define_module_function(fast_gl, "vis_init", ruby_vis_init, 0);
	rb_define_module_function(fast_gl, "vis_draw", ruby_vis_draw, 0);
	rb_define_module_function(fast_gl, "vis_loop", ruby_vis_loop, 0);
	rb_define_module_function(fast_gl, "push", ruby_push, -1);
	rb_define_module_function(fast_gl, "update_datasets", ruby_update_datasets, -1);
	rb_define_module_function(fast_gl, "pending", ruby_pending, 0);
	rb_define_module_function(fast_gl, "state", ruby_state, -1);
	rb_define_module_function(fast_gl, "vis_cleanup", ruby_vis_cleanup, 0);

	RB_GC_GUARD(fast_gl); // TODO: remove when fast_gl is used
}
