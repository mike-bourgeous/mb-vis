/*
 * X11 event handling.
 *
 * Copied from glhtui, without its menu and menu editing code.
 */
#include "fast_gl.h"

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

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

// Latest button+modifier state from X input events
static unsigned int modifier_state = 0;

static glhtui_mouse_drag drag[] = {
	{ .button = 1 }, // left
	{ .button = 2 }, // middle
	{ .button = 3 }, // right
	{ .button = 4 }, // scroll
	{ .button = 5 }, // scroll
	{ .button = 6 }, // other
};

static void key_pressed(KeySym key, int alt)
{
	switch(key)
	{
		case XK_Escape:
			gl_win.close_requested = 1;
			break;

		case XK_Return:
			if (alt) {
				set_fullscreen(!gl_win.fs);
			}
			break;

		// TODO: F1/F2 started and stopped recording, and F10/F11 saved
		// PNGs, in glhtui
	}
}

static void drag_start(int x, int y, int button)
{
	// Mice can have more buttons than we track (e.g. back and forward)
	if (button < 1 || (size_t)button > ARRAY_SIZE(drag)) {
		return;
	}

	int idx = button - 1;

	DEBUG_OUT("drag started: button: %i x: %i y: %i\n", button, x, y);
	drag[idx].drag = 1;
	drag[idx].dx = 0;
	drag[idx].dy = 0;
	drag[idx].old_x = x;
	drag[idx].old_y = y;
	drag[idx].start_x = x;
	drag[idx].start_y = y;
}

static void drag_move(int x, int y)
{
	for(size_t i = 0; i < ARRAY_SIZE(drag); i++) {
		if(drag[i].drag) {
			drag[i].dx = x - drag[i].old_x;
			drag[i].dy = y - drag[i].old_y;
			drag[i].old_x = x;
			drag[i].old_y = y;
			DEBUG_OUT("dragging: button: %i dx: %i dy: %i\n", drag[i].button, drag[i].dx, drag[i].dy);
		}
	}
}

static void drag_end(__attribute__((__unused__)) int x, __attribute__((__unused__)) int y, int button)
{
	// Mice can have more buttons than we track (e.g. back and forward)
	if (button < 1 || (size_t)button > ARRAY_SIZE(drag)) {
		return;
	}

	int idx = button - 1;

	DEBUG_OUT("drag finished: button: %i dx: %i dy: %i\n",
			button, x - drag[button - 1].start_x, y - drag[button - 1].start_y); // XXX: This doesn't handle multi-button drags

	drag[idx].drag = 0;
	drag[idx].dx = 0;
	drag[idx].dy = 0;
	drag[idx].old_x = 0;
	drag[idx].old_y = 0;
	drag[idx].start_x = 0;
	drag[idx].start_y = 0;
}

void handle_events(void)
{
	XEvent event;
	KeySym key;

	// FIXME: something makes the whole OS very slow when moving or resizing the glhtui window

	/* Handle the events in the queue */
	while(XPending(gl_win.dpy) > 0)
	{
		/* Get the next event on the queue */
		XNextEvent(gl_win.dpy, &event);

		if(event.type == ConfigureNotify) {
			DEBUG_OUT("Configure notify event:\n\tx=%d\n\ty=%d\n\tw=%d\n\th=%d\n\tbw=%d\n\tovr_rdir=%d\n\t\n\ts_e=%d\n",
					event.xconfigure.x, event.xconfigure.y,
					event.xconfigure.width, event.xconfigure.height,
					event.xconfigure.border_width,
					(int)event.xconfigure.override_redirect,
					(int)event.xconfigure.send_event
				);

			window_resized(event.xconfigure.x, event.xconfigure.y, event.xconfigure.width, event.xconfigure.height);
			continue;
		}

		// TODO: let visualizations handle events first, as glhtui layers did

		/* Handle the event */
		switch(event.type)
		{
			case MotionNotify:
				modifier_state = event.xmotion.state;
				drag_move(event.xmotion.x, event.xmotion.y);
				break;

			case ButtonPress:
				modifier_state = event.xbutton.state;
				drag_start(event.xbutton.x, event.xbutton.y, event.xbutton.button);
				break;

			case ButtonRelease:
				modifier_state = event.xbutton.state;
				drag_end(event.xbutton.x, event.xbutton.y, event.xbutton.button);
				break;

			case KeyPress:
				modifier_state = event.xkey.state;
				key = XLookupKeysym(&event.xkey, 0);
				key_pressed(key, event.xkey.state & Mod1Mask);
				break;

			case KeyRelease:
				// FIXME: when shift is released, the release event has shift set
				modifier_state = event.xkey.state;
				break;

			case ClientMessage:
				// See the call(s) to XInternAtom in fast_gl.c
				if (event.xclient.message_type == XInternAtom(gl_win.dpy, "WM_PROTOCOLS", False) &&
						(Atom)event.xclient.data.l[0] == XInternAtom(gl_win.dpy, "WM_DELETE_WINDOW", False)) {
					INFO_OUT("Window manager close event received\n");
					gl_win.close_requested = 1;
				}
				break;

			case Expose:
				break;

			default:
				INFO_OUT("Ignored X event with type=%d\n", event.type);
				break;
		}
	}
}
