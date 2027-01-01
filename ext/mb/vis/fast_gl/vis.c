/*
 * Data visualization layer for glhtui.  Super hackish and based on ancient
 * code; should rewrite with something modern.
 * (C)2018-2020 Mike Bourgeous
 *
 * Open the FIFO created ni /tmp/gl-vis-fifo.XXXXXX/data-fifo and write stuff:
 *
 * BEGIN (obsolete) starts a new dataset (no data will be drawn until the second time BEGIN is received)
 * RESET clears all data and returns to the loading animation
 * DATA [x] [y] [z] [r] [g] [b] [a] [disconnect] adds a data point
 * BINDATA [num_points] reads num_points binary points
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
static int init_layer(__attribute__((unused)) glhtui_layer *layer)
{
	INFO_OUT("Visualization layer init\n");

	vis_state.label_font = render_glyphset("/usr/share/glhtui/DejaVuSans.ttf", 300);
	if(vis_state.label_font == NULL) {
		ERROR_OUT("Error rendering label font\n");
		return -1;
	}

	vis_state.mono_font = render_glyphset("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf", 300);
	if(vis_state.mono_font == NULL) {
		ERROR_OUT("Error rendering monospace font\n");
		return -1;
	}

	// TODO: Maybe try doing sequential numbering, removing stale FIFOs (use flock to check staleness)
	// TODO: Maybe allow setting the fifo path using an environment variable
	snprintf(vis_state.tempdir, PATH_MAX, "/tmp/gl-vis-fifo.XXXXXX");
	if(!mkdtemp(vis_state.tempdir)) {
		ERRNO_OUT("Error creating temporary directory for visualization data FIFO %s", vis_state.tempdir);
		return -1;
	}

	INFO_OUT("Visualization FIFO directory: %s\n", vis_state.tempdir);

	snprintf(vis_state.tempfile, PATH_MAX, "%.4085s/data-fifo", vis_state.tempdir);
	if(mkfifo(vis_state.tempfile, 0600)) {
		ERRNO_OUT("Error creating visualization data FIFO %s", vis_state.tempfile);
		rmdir(vis_state.tempdir);
		return -1;
	}

	INFO_OUT("Visualization FIFO: \e[1;35m%s\e[0m\n", vis_state.tempfile);

	vis_state.line_size = 4096;
	vis_state.line = calloc(1, 4096);
	if(vis_state.line == NULL) {
		ERRNO_OUT("Error allocating input line buffer\n");
		unlink(vis_state.tempfile);
		rmdir(vis_state.tempdir);
		return -1;
	}

	// Opening for both reading and writing means we won't block waiting
	// for a writer, while other processes can still open the FIFO for
	// writing.
	vis_state.readfile = fopen(vis_state.tempfile, "wb+");
	if(!vis_state.readfile) {
		ERRNO_OUT("Error opening data FIFO %s for buffered reading", vis_state.tempfile);
		free(vis_state.line);
		unlink(vis_state.tempfile);
		rmdir(vis_state.tempdir);
		return -1;
	}

	if(nl_set_nonblock(fileno(vis_state.readfile), 1)) {
		ERROR_OUT("Error setting non-blocking I/O on data FIFO\n");
		fclose(vis_state.readfile);
		free(vis_state.line);
		unlink(vis_state.tempfile);
		rmdir(vis_state.tempdir);
		return -1;
	}

	if (CHECK_NULL(vis_state.datasets = nl_fifo_create())) {
		ERROR_OUT("Error allocating list of datasets.\n");
		fclose(vis_state.readfile);
		free(vis_state.line);
		unlink(vis_state.tempfile);
		rmdir(vis_state.tempdir);
		return -1;
	}

	vis_init_dataset(&vis_state.current_data, 0);
	vis_init_dataset(&vis_state.new_data, -1);
	vis_init_dataset(&vis_state.overlay, -100);
	vis_clear_dataset(&vis_state.overlay);
	vis_set_dataset_axes(&vis_state.overlay, &(struct axes){.mode = AXES_NONE});
	vis_set_dataset_grid(&vis_state.overlay, &(struct grid){.mode = GRID_NONE}, 0);

	if (nl_fifo_put(vis_state.datasets, &vis_state.current_data) <= 0) {
		ERROR_OUT("Error adding current_data as dataset 0\n");
		nl_fifo_destroy(vis_state.datasets);
		fclose(vis_state.readfile);
		free(vis_state.line);
		unlink(vis_state.tempfile);
		rmdir(vis_state.tempdir);
		return -1;
	}

	vis_init_camera(&vis_state.camera);
	vis_reset_grid(&vis_state.grid);
	vis_reset_axes(&vis_state.axes);

	vis_state.read_enabled = 1;

	return 0;
}

/* Clean up before unloading the layer */
static void cleanup_layer(__attribute__((unused)) glhtui_layer *layer)
{
	INFO_OUT("Visualization layer cleanup\n");

	DEBUG_OUT("Closing input FIFO\n");
	if(fclose(vis_state.readfile)) {
		ERRNO_OUT("Error closing input file");
	}
	vis_state.readfile = NULL;
	vis_state.readfd = -1;

	DEBUG_OUT("Removing input FIFO and directory\n");
	if(unlink(vis_state.tempfile)) {
		ERRNO_OUT("Error removing data FIFO %s", vis_state.tempfile);
	}
	if(rmdir(vis_state.tempdir)) {
		ERRNO_OUT("Error removing temporary directory %s", vis_state.tempdir);
	}

	DEBUG_OUT("Cleaning up standard datasets\n");
	vis_cleanup_dataset(&vis_state.overlay);
	vis_cleanup_dataset(&vis_state.new_data);
	vis_cleanup_dataset(&vis_state.current_data);

	DEBUG_OUT("Clearing additional datasets\n");
	vis_clear_datasets();
	nl_fifo_remove(vis_state.datasets, &vis_state.current_data);
	nl_fifo_destroy(vis_state.datasets);
	vis_state.datasets = NULL;

	DEBUG_OUT("Deleting font\n");
	delete_glyphset(vis_state.label_font);

	free(vis_state.line);
}

/* Update the state of the layer - called once per screen refresh (even if frame rate is lagging) (this may no longer be true in 2022?) */
static void update_layer(__attribute__((unused)) glhtui_layer *l)
{
	if (vis_state.frame_delay > 0) {
		vis_state.frame_delay--;
	} else {
		vis_fifo_read_loop();
	}

	vis_update_camera(&vis_state.camera);

	vis_update_datasets();
	vis_update_dataset(&vis_state.overlay);

	vis_state.frame++;
}

/* Draw the layer */
static void draw_layer(__attribute__((unused)) glhtui_layer *layer)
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

/* Layer info used by glhtui to load the layer */
glhtui_layer _LAYER_INFO = {
	/* Info */
	.name = "Data visualization",
	.author = "Mike Bourgeous",

	/* Callbacks */
	.init = init_layer,
	.cleanup = cleanup_layer,
	.update_layer = update_layer,
	.draw_layer = draw_layer,
	.process_event = vis_process_event,

	/* Attributes */
	.group = GLHTUI_BACKGROUND,
};
