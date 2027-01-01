/*
 * Event handling for the data visualization layer for glhtui.
 * (C)2020 Mike Bourgeous
 */
#include "vis.h"

static int keypress(KeySym key, int shift, int control, int alt)
{
	int handled = 0;

	/* Not all keys will be passed to the layer - some keys will be kept by the global handler (such as Esc) */
	switch(key) {
		case XK_1:
			if (alt) {
				struct dataset *d = vis_find_existing_dataset(1);
				if (d != NULL) {
					vis_set_dataset_visible(d, d->visible > 0 ? 0 : 1);
				}
			} else if (shift) {
				vis_state.axes.x_axis = !vis_state.axes.x_axis;
			} else if (control) {
				vis_state.grid.right_wall = !vis_state.grid.right_wall;
			} else {
				vis_state.grid.left_wall = !vis_state.grid.left_wall;
			}
			break;

		case XK_2:
			if (alt) {
				struct dataset *d = vis_find_existing_dataset(2);
				if (d != NULL) {
					vis_set_dataset_visible(d, d->visible > 0 ? 0 : 1);
				}
			} else if (shift) {
				vis_state.axes.y_axis = !vis_state.axes.y_axis;
			} else if (control) {
				vis_state.grid.top_wall = !vis_state.grid.top_wall;
			} else {
				vis_state.grid.bottom_wall = !vis_state.grid.bottom_wall;
			}
			break;

		case XK_3:
			if (alt) {
				struct dataset *d = vis_find_existing_dataset(3);
				if (d != NULL) {
					vis_set_dataset_visible(d, d->visible > 0 ? 0 : 1);
				}
			} else if (shift) {
				vis_state.axes.z_axis = !vis_state.axes.z_axis;
			} else if (control) {
				vis_state.grid.front_wall = !vis_state.grid.front_wall;
			} else {
				vis_state.grid.back_wall = !vis_state.grid.back_wall;
			}
			break;

		case XK_0:
		case XK_4:
		case XK_5:
		case XK_6:
		case XK_7:
		case XK_8:
		case XK_9:
			if (alt) {
				struct dataset *d = vis_find_existing_dataset(key - XK_0);
				if (d != NULL) {
					vis_set_dataset_visible(d, d->visible > 0 ? 0 : 1);
				}
			}
			break;

		case XK_M:
		case XK_m:
			switch(vis_state.default_mode) {
				case DRAW_POINTS:
					vis_state.default_mode = DRAW_LINES;
					break;

				case DRAW_LINES:
					vis_state.default_mode = DRAW_TRIANGLES;
					break;

				case DRAW_TRIANGLES:
					vis_state.default_mode = DRAW_FAN;
					break;

				case DRAW_FAN:
					vis_state.default_mode = DRAW_QUADS;
					break;

				case DRAW_QUADS:
				default:
					vis_state.default_mode = DRAW_POINTS;
					break;
			}
			break;

		case XK_space:
			vis_state.read_enabled = !vis_state.read_enabled; // pause/unpause visualization data updates
			break;

		case XK_period:
			vis_state.read_enabled = -1; // single-step visualization updates
			break;

		case XK_Escape:
			vis_state.lock_frames = 0;
			break;

		case XK_Home:
			vis_state.camera.input = vis_state.camera.orig;
			break;

		case XK_End:
			vis_reset_camera(&vis_state.camera);
			break;

		case XK_G:
		case XK_g:
			if (shift) {
				vis_state.axes.mode += 1;
				if (vis_state.axes.mode > AXES_LAST) {
					vis_state.axes.mode = AXES_FIRST;
				}
			} else {
				vis_state.grid.mode += 1;
				if (vis_state.grid.mode > GRID_LAST) {
					vis_state.grid.mode = GRID_FIRST;
				};
			}
			break;

		case XK_W:
		case XK_w:
			vis_zoom_camera(&vis_state.camera, -1);
			break;

		case XK_S:
		case XK_s:
			vis_zoom_camera(&vis_state.camera, 1);
			break;

		case XK_A:
		case XK_a:
			vis_move_camera(&vis_state.camera, 10, 0, 0);
			break;

		case XK_D:
		case XK_d:
			vis_move_camera(&vis_state.camera, -10, 0, 0);
			break;

		case XK_C:
		case XK_c:
			if (control && alt) {
				INFO_OUT("\e[1;32mUser requested log of camera state:\e[0m\n");
				vis_log_camera_state(&vis_state.camera.input);
			} else {
				vis_move_camera(&vis_state.camera, 0, 10, 0);
			}
			break;

		case XK_V:
		case XK_v:
			vis_move_camera(&vis_state.camera, 0, -10, 0);
			break;

		case XK_X:
		case XK_x:
			if (alt) {
				// 30 degree rotations (sign differs from others deliberately)
				vis_rotate_camera(&vis_state.camera, shift ? 300 : -300, 0, 0);
			} else if (control) {
				vis_scale_camera(&vis_state.camera, shift ? 1 : -1, 0, 0);
			} else {
				vis_spin_camera(&vis_state.camera, shift ? 1 : -1, 0, 0);
			}
			break;

		case XK_Y:
		case XK_y:
			if (alt) {
				// 30 degree rotations
				vis_rotate_camera(&vis_state.camera, 0, shift ? -300 : 300, 0);
			} else if (control) {
				vis_scale_camera(&vis_state.camera, 0, shift ? 1 : -1, 0);
			} else {
				vis_spin_camera(&vis_state.camera, 0, shift ? 1 : -1, 0);
			}
			break;

		case XK_Z:
		case XK_z:
			if (alt) {
				// 30 degree rotations
				vis_rotate_camera(&vis_state.camera, 0, 0, shift ? -300 : 300);
			} else if (control) {
				vis_scale_camera(&vis_state.camera, 0, 0, shift ? 1 : -1);
			} else {
				vis_spin_camera(&vis_state.camera, 0, 0, shift ? 1 : -1);
			}
			break;
	}

	return handled;
}

int vis_process_event(__attribute__((unused)) glhtui_layer *l, XEvent *event)
{
	int handled = 0;

	switch(event->type)
	{
		case MotionNotify:
			// Drag to rotate or move camera
			if (drag[0].drag || drag[1].drag || drag[2].drag) {
				int x = 0, y = 0, yspan = 0;
				int xr = 0, yr = 0, zr = 0;

				if (drag[0].drag) {
					if (event->xmotion.state & ShiftMask) {
						vis_scroll_dataset_subsets(-drag[0].dx);
					} else {
						xr = drag[0].dy;
						yr = drag[0].dx;
					}
				}
				if (drag[1].drag) {
					if (event->xmotion.state & ShiftMask) {
						yspan = drag[1].dx + drag[1].dy;
					} else {
						x = drag[1].dx;
						y = -drag[1].dy;
					}
				}
				if (drag[2].drag) {
					zr = drag[2].dx + drag[2].dy;
				}

				vis_move_camera(&vis_state.camera, x, y, yspan);
				vis_rotate_camera(&vis_state.camera, xr, yr, zr);
			}

			break;

		case ButtonPress:
			// Zoom in/out with mousewheel, shift to try to preserve sizes
			if (event->xbutton.state & ShiftMask) {
				switch(event->xbutton.button) {
					case 4:
						vis_bump_fov(&vis_state.camera, -1);
						break;

					case 5:
						vis_bump_fov(&vis_state.camera, 1);
						break;
				}
			} else {
				switch(event->xbutton.button) {
					case 4:
						vis_zoom_camera(&vis_state.camera, -1);
						break;

					case 5:
						vis_zoom_camera(&vis_state.camera, 1);
						break;
				}
			}

			switch(event->xbutton.button) {
				case 8:
					vis_state.dataset_scroll_accel = 1;
					break;

				case 9:
					vis_state.dataset_scroll_accel = -1;
					break;
			}

			break;

		case ButtonRelease:
			switch(event->xbutton.button) {
				case 8:
				case 9:
					vis_state.dataset_scroll_accel = 0;
					break;
			}

			break;

		case KeyPress:
			handled = keypress(XLookupKeysym(&event->xkey, 0), event->xkey.state & ShiftMask, event->xkey.state & ControlMask, event->xkey.state & Mod1Mask);
			break;

		default:
			break;
	}

	/* Return GLHTUI_HANDLED if the event was used */
	return handled;
}
