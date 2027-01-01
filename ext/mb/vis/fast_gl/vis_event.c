/*
 * Keyboard and mouse controls for the visualization.
 * (C)2020 Mike Bourgeous
 */
#include "vis.h"

static void keypress(int key, int shift, int control, int alt)
{
	// input.c also handles some keys (such as Esc)
	switch(key) {
		case '1':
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

		case '2':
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

		case '3':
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

		case '0':
		case '4':
		case '5':
		case '6':
		case '7':
		case '8':
		case '9':
			if (alt) {
				struct dataset *d = vis_find_existing_dataset(key - '0');
				if (d != NULL) {
					vis_set_dataset_visible(d, d->visible > 0 ? 0 : 1);
				}
			}
			break;

		case 'm':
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

		case ' ':
			vis_state.read_enabled = !vis_state.read_enabled; // pause/unpause visualization data updates
			break;

		case '.':
			vis_state.read_enabled = -1; // single-step visualization updates
			break;

		case KEY_ESCAPE:
			vis_state.lock_frames = 0;
			break;

		case KEY_HOME:
			vis_restore_camera(&vis_state.camera);
			break;

		case KEY_END:
			vis_reset_camera(&vis_state.camera);
			break;

		case 'g':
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

		case 'w':
			vis_zoom_camera(&vis_state.camera, -1);
			break;

		case 's':
			vis_zoom_camera(&vis_state.camera, 1);
			break;

		case 'a':
			vis_move_camera(&vis_state.camera, 10, 0, 0);
			break;

		case 'd':
			vis_move_camera(&vis_state.camera, -10, 0, 0);
			break;

		case 'c':
			if (control && alt) {
				PRINT_OUT("\e[1;32mUser requested log of camera state:\e[0m\n");
				vis_log_camera_state(&vis_state.camera.input);
			} else {
				vis_move_camera(&vis_state.camera, 0, 10, 0);
			}
			break;

		case 'v':
			vis_move_camera(&vis_state.camera, 0, -10, 0);
			break;

		case 'x':
			if (alt) {
				// 30 degree rotations (sign differs from others deliberately)
				vis_rotate_camera(&vis_state.camera, shift ? 300 : -300, 0, 0);
			} else if (control) {
				vis_scale_camera(&vis_state.camera, shift ? 1 : -1, 0, 0);
			} else {
				vis_spin_camera(&vis_state.camera, shift ? 1 : -1, 0, 0);
			}
			break;

		case 'y':
			if (alt) {
				// 30 degree rotations
				vis_rotate_camera(&vis_state.camera, 0, shift ? -300 : 300, 0);
			} else if (control) {
				vis_scale_camera(&vis_state.camera, 0, shift ? 1 : -1, 0);
			} else {
				vis_spin_camera(&vis_state.camera, 0, shift ? 1 : -1, 0);
			}
			break;

		case 'z':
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
}

void vis_process_event(const struct input_event *event)
{
	switch(event->type)
	{
		case INPUT_MOTION:
			// Drag to rotate or move camera
			if (drag[0].drag || drag[1].drag || drag[2].drag) {
				int x = 0, y = 0, yspan = 0;
				int xr = 0, yr = 0, zr = 0;

				if (drag[0].drag) {
					if (event->shift) {
						vis_scroll_dataset_subsets(-drag[0].dx);
					} else {
						xr = drag[0].dy;
						yr = drag[0].dx;
					}
				}
				if (drag[1].drag) {
					if (event->shift) {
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

		case INPUT_BUTTON_DOWN:
			// Zoom in/out with mousewheel, shift to try to preserve sizes
			if (event->shift) {
				switch(event->button) {
					case 4:
						vis_bump_fov(&vis_state.camera, -1);
						break;

					case 5:
						vis_bump_fov(&vis_state.camera, 1);
						break;
				}
			} else {
				switch(event->button) {
					case 4:
						vis_zoom_camera(&vis_state.camera, -1);
						break;

					case 5:
						vis_zoom_camera(&vis_state.camera, 1);
						break;
				}
			}

			switch(event->button) {
				case 8:
					vis_state.dataset_scroll_accel = 1;
					break;

				case 9:
					vis_state.dataset_scroll_accel = -1;
					break;
			}

			break;

		case INPUT_BUTTON_UP:
			switch(event->button) {
				case 8:
				case 9:
					vis_state.dataset_scroll_accel = 0;
					break;
			}

			break;

		case INPUT_KEY:
			keypress(event->key, event->shift, event->control, event->alt);
			break;
	}
}
