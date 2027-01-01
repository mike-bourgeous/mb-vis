/* event.c - event handler */
#include "glhtui.h"

// Latest button+modifier state from X input events
unsigned int modifier_state = 0;

glhtui_mouse_drag drag[] = { {
	.button	= 1,	/* left */
	.drag	= FALSE,
	.dx	= 0,
	.dy	= 0,
	.old_x	= 0,
	.old_y	= 0,
	.start_x= 0,
	.start_y= 0,
}, {
	.button	= 2,	/* middle */
	.drag	= FALSE,
	.dx	= 0,
	.dy	= 0,
	.old_x	= 0,
	.old_y	= 0,
	.start_x= 0,
	.start_y= 0,
}, {
	.button	= 3,	/* right */
	.drag	= FALSE,
	.dx	= 0,
	.dy	= 0,
	.old_x	= 0,
	.old_y	= 0,
	.start_x= 0,
	.start_y= 0,
}, {
	.button	= 4,	/* scroll */
	.drag	= FALSE,
	.dx	= 0,
	.dy	= 0,
	.old_x	= 0,
	.old_y	= 0,
	.start_x= 0,
	.start_y= 0,
}, {
	.button	= 5,	/* scroll */
	.drag	= FALSE,
	.dx	= 0,
	.dy	= 0,
	.old_x	= 0,
	.old_y	= 0,
	.start_x= 0,
	.start_y= 0,
}, {
	.button	= 6,	/* other */
	.drag	= FALSE,
	.dx	= 0,
	.dy	= 0,
	.old_x	= 0,
	.old_y	= 0,
	.start_x= 0,
	.start_y= 0,
}, };

/* FIXME: This editing stuff is all in the completely wrong place */
static int delta = 1;

/* TODO: pass keypress to layers only if not handled globally */
static int key_pressed(glhtui_menu *menu, KeySym key, __attribute__((unused)) int shift, int control, int alt) /* {{{ */
{
	switch(key)
	{
		case XK_e:
			/* Switch to edit mode if allowed */
			if(edit) {
				printf("Edit mode\n");
				menu->edit = TRUE;
			}
			break;

		case XK_r:
			/* Switch to normal mode */
			menu->edit = FALSE;
			printf("Normal mode\n");
			break;

		case XK_Escape:
			if(!menu->closing) {
				glhtui_play_sound("exit.flac", NULL, "/usr/share/theater/");
				menu->closing = 1;
			} else {
				menu->done = 1;
			}
			break;

		case XK_Return:
			if (alt) {
				set_fullscreen(!gl_win.fs);
			}
			break;

		case XK_F1:
			if (control) {
				start_recording(RECORD_PNGS, "/tmp/glhtui");
			} else {
				start_recording(RECORD_RAW, "/tmp/glhtui.bgra.data");
			}
			break;

		case XK_F2:
			end_recording();
			break;

		case XK_F10:
			if(save_png == 0) {
				save_png = 1;
			}
			break;

		case XK_F11:
			save_png = -!save_png;
			break;
	}

	if(menu->edit) {
		if(menu->current_item >= 0) {
			/* Size of current menu item */
			float width = menu->menu_items[menu->current_item].xmax - menu->menu_items[menu->current_item].xmin; 
			float height = menu->menu_items[menu->current_item].ymax - menu->menu_items[menu->current_item].ymin; 
			
			/* Center of current menu item */
			float x = (menu->menu_items[menu->current_item].xmax + menu->menu_items[menu->current_item].xmin) * 0.5;
			float y = (menu->menu_items[menu->current_item].ymax + menu->menu_items[menu->current_item].ymin) * 0.5;

			/* Actions to perform only when a menu item is selected */
			switch(key) {
				case XK_c:
					/* Center the menu item horizontally */
					x = (float)xres / 2.0;
					menu->menu_items[menu->current_item].xmin = x - width * 0.5;
					menu->menu_items[menu->current_item].xmax = x + width * 0.5;
					break;
				case XK_v:
					/* Center the menu item vertically */
					y = (float)yres / 2.0;
					menu->menu_items[menu->current_item].ymin = y - height * 0.5;
					menu->menu_items[menu->current_item].ymax = y + height * 0.5;
					break;
				case XK_s:
					/* Snap the menu item to the closest multiple of 16 pixels */
					x = roundf(x / 16.0) * 16.0;
					y = roundf(y / 16.0) * 16.0;
					width = roundf(width / 16.0) * 16.0;
					height = roundf(height / 16.0) * 16.0;

					/* Enforce a minimum size */
					if(fabs(width) < 16.0) {
						width = copysign(16.0, width);
					}

					if(fabs(height) < 16.0) {
						height = copysign(16.0, height);
					}

					/* Assign the new values */
					menu->menu_items[menu->current_item].xmin = x - width * 0.5;
					menu->menu_items[menu->current_item].xmax = x + width * 0.5;
					menu->menu_items[menu->current_item].ymin = y - height * 0.5;
					menu->menu_items[menu->current_item].ymax = y + height * 0.5;
					break;
				case XK_Up:
					/* Move menu item up */
					menu->menu_items[menu->current_item].ymin -= delta;
					menu->menu_items[menu->current_item].ymax -= delta;
					break;
				case XK_Down:
					/* Move menu item down */
					menu->menu_items[menu->current_item].ymin += delta;
					menu->menu_items[menu->current_item].ymax += delta;
					break;
				case XK_Left:
					/* Move menu item left */
					menu->menu_items[menu->current_item].xmin -= delta;
					menu->menu_items[menu->current_item].xmax -= delta;
					break;
				case XK_Right:
					/* Move menu item right */
					menu->menu_items[menu->current_item].xmin += delta;
					menu->menu_items[menu->current_item].xmax += delta;
					break;
				case XK_Page_Up:
					/* Make menu item wider */
					menu->menu_items[menu->current_item].xmax += delta;
					break;
				case XK_Page_Down:
					/* Make menu item narrower */
					menu->menu_items[menu->current_item].xmax -= delta;
					break;
				case XK_Home:
					/* Make menu item taller */
					menu->menu_items[menu->current_item].ymax += delta;
					break;
				case XK_End:
					/* Make menu item shorter */
					menu->menu_items[menu->current_item].ymax -= delta;
					break;
				case XK_bracketleft:
					/* Make menu item smaller */
					if(width != 0.0 && height != 0.0) {
						width -= copysign((float)delta * (width / height) * 2.0, width);
						height -= copysign((float)delta * 2.0, height);
					}

					/* Don't let the menu item get too small */
					if(width != 0.0 && height != 0.0) {
						menu->menu_items[menu->current_item].xmin = x - width * 0.5;
						menu->menu_items[menu->current_item].xmax = x + width * 0.5;
						menu->menu_items[menu->current_item].ymin = y - height * 0.5;
						menu->menu_items[menu->current_item].ymax = y + height * 0.5;
					}
					break;
				case XK_bracketright:
					/* Make menu item larger */
					if(width != 0.0 && height != 0.0) {
						width += copysign((float)delta * (width / height) * 2.0, width);
						height += copysign((float)delta * 2.0, height);
						menu->menu_items[menu->current_item].xmin = x - width * 0.5;
						menu->menu_items[menu->current_item].xmax = x + width * 0.5;
						menu->menu_items[menu->current_item].ymin = y - height * 0.5;
						menu->menu_items[menu->current_item].ymax = y + height * 0.5;
					}
					break;
			}
		}
		switch(key) {
			case XK_1:
				/* Set delta - make this powers of two? */
				delta = 1;
				break;
			case XK_2:
				delta = 2;
				break;
			case XK_3:
				delta = 3;
				break;
			case XK_4:
				delta = 4;
				break;
			case XK_5:
				delta = 5;
				break;
			case XK_6:
				delta = 6;
				break;
			case XK_7:
				delta = 7;
				break;
			case XK_8:
				delta = 8;
				break;
			case XK_9:
				delta = 9;
				break;
			case XK_0:
				delta = 20;
				break;
			case XK_Tab:
				if(++menu->current_item >= menu->num_menu_items)
					menu->current_item = 0;
				break;
			case XK_grave:
				if(--menu->current_item < 0)
					menu->current_item = menu->num_menu_items - 1;
				break;
			case XK_n:
			case XK_N:
				/* Add a blank menu item */
				printf("add item\n");
				add_menu_item(menu);
				break;
			case XK_d:
			case XK_D:
				/* Mark or unmark the current menu item for deletion */
				remove_menu_item(menu, menu->current_item);
				break;
		}
	} else {
		switch(key) {
			case XK_Up:
			case XK_Left:
			case XK_Page_Up:
				previous_menu_item(menu);
				break;

			case XK_Down:
			case XK_Right:
			case XK_Page_Down:
				next_menu_item(menu);
				break;

			case XK_Return:
			case XK_KP_Enter:
				if(menu->current_item >= 0 && !menu->closing && !menu->opening) {
					activate_menu_item(menu, menu->current_item);
				}
				break;
		}
	}

	return GLHTUI_HANDLED;
} /* }}} */

static void drag_start(int x, int y, int button)
{
	int idx = button - 1;

	DEBUG_OUT("glhtui: event.c: drag started: button: %i x: %i y: %i\n", button, x, y);
	drag[idx].drag = TRUE;
	drag[idx].dx = 0;
	drag[idx].dy = 0;
	drag[idx].old_x = x;
	drag[idx].old_y = y;
	drag[idx].start_x = x;
	drag[idx].start_y = y;
}

static void drag_move(int x, int y)
{
	for(size_t i = 0; i < sizeof(drag) / sizeof(drag[0]); i++) {
		if(drag[i].drag) {
			drag[i].dx = x - drag[i].old_x;
			drag[i].dy = y - drag[i].old_y;
			drag[i].old_x = x;
			drag[i].old_y = y;
			DEBUG_OUT("glhtui: event.c: dragging: button: %i dx: %i dy: %i\n", drag[i].button, drag[i].dx, drag[i].dy);
		}
	}
}

static void drag_end(DEBUG_UNUSED int x, DEBUG_UNUSED int y, int button)
{
	int idx = button - 1;

	DEBUG_OUT("glhtui: event.c: drag finished: button: %i dx: %i dy: %i\n",
			button, x - drag[button - 1].start_x, y - drag[button - 1].start_y); // XXX: This doesn't handle multi-button drags

	drag[idx].drag = FALSE;
	drag[idx].dx = 0;
	drag[idx].dy = 0;
	drag[idx].old_x = 0;
	drag[idx].old_y = 0;
	drag[idx].start_x = 0;
	drag[idx].start_y = 0;
}

void handle_events(glhtui_menu *menu)
{
	XEvent event;
	KeySym key;
	int previous_item = menu == NULL ? -1 : menu->current_item;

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

		/* See if any layers want the event - TODO: do this after checking for global events */
		if(process_layer_event(&event)) {
			/* If the event was handled, move to the next event */
			DEBUG_OUT("a layer handled an event of type %i\n", event.type);
			continue;
		}

		if(menu == NULL) {
			continue;
		}

		/* Handle the event */
		switch(event.type)
		{
			case MotionNotify:
				modifier_state = event.xmotion.state;
				drag_move(event.xmotion.x, event.xmotion.y);

				if(menu->edit) {
					/* Make dragging move and scale menu items */
					if(drag[0].drag && menu->current_item >= 0) {
						menu->menu_items[menu->current_item].xmin += (float)drag[0].dx * src_xres / xres;
						menu->menu_items[menu->current_item].xmax += (float)drag[0].dx * src_xres / xres;
						menu->menu_items[menu->current_item].ymin += (float)drag[0].dy * src_yres / yres;
						menu->menu_items[menu->current_item].ymax += (float)drag[0].dy * src_yres / yres;
					}
					if(drag[2].drag && menu->current_item >= 0) {
						menu->menu_items[menu->current_item].xmax += (float)drag[2].dx * src_xres / xres;
						menu->menu_items[menu->current_item].ymax += (float)drag[2].dy * src_yres / yres;
					}
				} else {
					menu_mouse_moved(menu, event.xmotion.x, event.xmotion.y);
				}

				break;

			case ButtonPress:
				modifier_state = event.xbutton.state;
				menu_mouse_pressed(menu, event.xbutton.x, event.xbutton.y, event.xbutton.button);
				drag_start(event.xbutton.x, event.xbutton.y, event.xbutton.button);
				break;

			case ButtonRelease:
				modifier_state = event.xbutton.state;
				drag_end(event.xbutton.x, event.xbutton.y, event.xbutton.button);

				if(edit) {
					switch(event.xbutton.button) {
						case 4:
							key_pressed(menu, XK_bracketright, 0, 0, 0);
							break;

						case 5:
							key_pressed(menu, XK_bracketleft, 0, 0, 0);
							break;
					}
				} else {
					menu_mouse_released(menu, event.xbutton.x, event.xbutton.y, event.xbutton.button);
				}

				break;

			case KeyPress:
				modifier_state = event.xkey.state;
				key = XLookupKeysym(&event.xkey, 0);
				key_pressed(menu, key, event.xkey.state & ShiftMask, event.xkey.state & ControlMask, event.xkey.state & Mod1Mask);
				break;

			case KeyRelease:
				// FIXME: when shift is released, the release event has shift set
				modifier_state = event.xkey.state;
				break;

			case ClientMessage:
				// See the call(s) to XInternAtom in opengl.c
				if(!strncmp(XGetAtomName(gl_win.dpy, event.xclient.message_type), "WM_PROTOCOLS", 12))
				{
					INFO_OUT("Window manager close event received\n");
					menu->done = 1;
				}
				break;

			case Expose:
				break;

			default:
				INFO_OUT("Ignored X event with type=%d\n", event.type);
				break;
		}
	}

	if(menu != NULL && previous_item != menu->current_item && !menu->closing && !menu->opening && menu->current_item >= 0) {
		glhtui_play_sound("mouseover.flac", NULL, "/usr/share/theater/");
	}
}


