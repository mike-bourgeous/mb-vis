/*
 * Data visualization, copied from a glhtui plugin.  Super hackish and based on ancient
 * code; should rewrite with something modern.
 * (C)2018-2020 Mike Bourgeous
 *
 * These are the commands for FastGL.push, and for files given to bin/vis:
 *
 * BEGIN (obsolete) starts a new dataset (no data will be drawn until the second time BEGIN is received)
 * RESET clears all data and returns to the loading animation
 * DATA [x] [y] [z] [r] [g] [b] [a] [disconnect] adds a data point
 * BINDATA [num_points] is followed by num_points binary points (only in files; see GL.replay)
 * LABEL [x] [y] [z] [r] [g] [b] [a] [diameter] [text] adds a text label; start text with !CENTER to center text
 * LABEL_INDEX index r g b a diameter text     labels a point in the dataset; text may be $X$, $Y$, etc. (see vis_draw_label)
 * LABEL_SUBSET index r g b a diameter text    labals a point in the current subset of the dataset
 * RECORD [/tmp/filename] records raw data to a file or fifo (fifo preferred)
 * END_RECORDING stops recording
 * DATASET n GRID mode xmin xcenter xmax xstep ymin ycenter ymax ystep zmin zcenter zmax zstep left_wall right_wall back_wall front_wall bottom_wall top_wall alpha line_size hidden_lines
 * DATASET n AXES mode xmin xcenter xmax xstep ymin ycenter ymax ystep zmin zcenter zmax zstep x_axis y_axis z_axis alpha x_label y_label z_label hidden_lines
 *
 * TODO: more command docs
 *
 * Example (draws a V):
 *
 * BEGIN 3
 * DATA -0.5  0.5 0 1 0 0 1 0
 * DATA  0.0 -0.5 0 0 1 0 1 0
 * DATA  0.5  0.5 0 0 0 1 1 0
 * BEGIN 3
 */
#include "vis.h"

struct visualization_state vis_state;

/* Initialize the layer */
int vis_init(void)
{
	INFO_OUT("Visualization layer init\n");

	vis_state.label_font = render_glyphset("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", 300);
	vis_state.mono_font = render_glyphset("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf", 300);
	if (vis_state.label_font == NULL || vis_state.mono_font == NULL) {
		delete_glyphset(vis_state.label_font);
		delete_glyphset(vis_state.mono_font);
		memset(&vis_state, 0, sizeof(vis_state));
		return -1;
	}

	if (CHECK_NULL(vis_state.datasets = nl_fifo_create())) {
		ERROR_OUT("Error allocating list of datasets.\n");
		return -1;
	}

	vis_init_dataset(&vis_state.current_data, 0);
	vis_init_dataset(&vis_state.new_data, VIS_SCRATCH_ID);
	vis_init_dataset(&vis_state.overlay, VIS_OVERLAY_ID);
	vis_clear_dataset(&vis_state.overlay);
	vis_set_dataset_axes(&vis_state.overlay, &(struct axes){.mode = AXES_NONE});
	vis_set_dataset_grid(&vis_state.overlay, &(struct grid){.mode = GRID_NONE}, 0);

	if (nl_fifo_put(vis_state.datasets, &vis_state.current_data) <= 0) {
		ERROR_OUT("Error adding current_data as dataset 0\n");
		nl_fifo_destroy(vis_state.datasets);
		return -1;
	}

	vis_init_camera(&vis_state.camera);
	vis_reset_grid(&vis_state.grid);
	vis_reset_axes(&vis_state.axes);

	vis_state.read_enabled = 1;

	vis_queue_open();

	return 0;
}

/* Clean up before unloading the layer */
void vis_cleanup(void)
{
	INFO_OUT("Visualization layer cleanup\n");

	vis_queue_close();

	DEBUG_OUT("Cleaning up standard datasets\n");
	vis_cleanup_dataset(&vis_state.overlay);
	vis_cleanup_dataset(&vis_state.new_data);
	vis_cleanup_dataset(&vis_state.current_data);

	DEBUG_OUT("Clearing additional datasets\n");
	vis_clear_datasets();
	nl_fifo_remove(vis_state.datasets, &vis_state.current_data);
	nl_fifo_destroy(vis_state.datasets);
	vis_state.datasets = NULL;

	vis_cleanup_points();

	DEBUG_OUT("Deleting fonts\n");
	delete_glyphset(vis_state.label_font);
	delete_glyphset(vis_state.mono_font);

	memset(&vis_state, 0, sizeof(vis_state));
}

/* Update the state of the layer - called once per screen refresh (even if frame rate is lagging) (this may no longer be true in 2022?) */
void vis_update(void)
{
	if (vis_state.frame_delay > 0) {
		vis_state.frame_delay--;
	} else {
		vis_read_commands();
	}

	vis_update_camera(&vis_state.camera);

	vis_update_datasets();
	vis_update_dataset(&vis_state.overlay);

	vis_state.frame++;
}

/* Draw the layer */
void vis_draw(void)
{
	DEBUG_OUT("Entering visualization plugin draw_layer\n");

	vis_state.draw_frame++;

	glEnable(GL_BLEND);
	glDisable(GL_TEXTURE_2D);

	glClear(GL_DEPTH_BUFFER_BIT);

	// Clear alpha (TODO: only clear background, not menu items)
	glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
	glClearColor(SRGB(0.027, 0.13, 0.176, 16.0 / 255.0)); // use nonzero baseline alpha so other applications are detectable at zero
	glClear(GL_COLOR_BUFFER_BIT);
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

	vis_apply_camera(&vis_state.camera, 1, 1, 1, 1);

	// Draw normal datasets (those with non-negative IDs)
	struct dataset *d;
	const struct nl_fifo_element *marker = NULL;
	while((d = nl_fifo_next(vis_state.datasets, &marker))) {
		if (d->id >= 0) {
			// This feels clunky; maybe try to tidy up this logic
			if (vis_state.draw_frame > 10 && d->last_frame + 10 <= vis_state.draw_frame) {
				ERROR_OUT("\e[33mDataset %d hasn't been drawn in a while; possible parent/child cycle\e[0m\n", d->id);
				d->last_frame = vis_state.draw_frame + 1200;
			}

			if (d->parent) {
				DEBUG_OUT("Skipping dataset %d; its parent will draw it.\n", d->id);
				continue;
			}

			DEBUG_OUT("Drawing normal dataset %d\n", d->id);
			vis_draw_dataset(d, 1.0);
		}
	}

	glMatrixMode(GL_PROJECTION);
	glPopMatrix();

	glMatrixMode(GL_MODELVIEW);
	glPopMatrix();

	// Draw overlay datasets (those with negative IDs)
	vis_apply_camera(&vis_state.camera, 0, 0, 0, 0);
	while((d = nl_fifo_next(vis_state.datasets, &marker))) {
		if (d->id < 0) {
			DEBUG_OUT("Drawing overlay dataset %d\n", d->id);
			vis_draw_dataset(d, 1.0);
		}
	}
	vis_draw_dataset(&vis_state.overlay, 1.0);

	glMatrixMode(GL_PROJECTION);
	glPopMatrix();

	glMatrixMode(GL_MODELVIEW);
	glPopMatrix();

	glDisable(GL_ALPHA_TEST);
}
