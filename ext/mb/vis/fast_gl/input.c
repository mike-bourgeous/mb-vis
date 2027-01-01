/*
 * Keyboard and mouse handling.
 *
 * Copied from glhtui, without its menu and menu editing code.
 */
#include "fast_gl.h"
#include "vis.h"

glhtui_mouse_drag drag[] = {
	{ .button = 1 }, // left
	{ .button = 2 }, // middle
	{ .button = 3 }, // right
	{ .button = 4 }, // scroll
	{ .button = 5 }, // scroll
	{ .button = 6 }, // other
};

static void key_pressed(int key, int alt)
{
	switch(key)
	{
		case KEY_ESCAPE:
			gl_win.close_requested = 1;
			break;

		case KEY_ENTER:
			if (alt) {
				window_set_fullscreen(!gl_win.fs);
			}
			break;

		case KEY_F1:
			start_recording("/tmp/mb-vis.bgra.data");
			break;

		case KEY_F2:
			end_recording();
			break;

		case KEY_F10:
			save_next_png();
			break;

		case KEY_F11:
			toggle_png_frames();
			break;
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

void handle_input(const struct input_event *event)
{
	// This comes first, as in glhtui, so drag[] has the previous movement
	if (vis_state.datasets) {
		vis_process_event(event);
	}

	switch (event->type) {
		case INPUT_KEY:
			key_pressed(event->key, event->alt);
			break;

		case INPUT_BUTTON_DOWN:
			drag_start(event->x, event->y, event->button);
			break;

		case INPUT_BUTTON_UP:
			drag_end(event->x, event->y, event->button);
			break;

		case INPUT_MOTION:
			drag_move(event->x, event->y);
			break;
	}
}
