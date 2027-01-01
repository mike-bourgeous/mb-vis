/*
 * Command FIFO handling for the visualization layer.
 * (C)2021 Mike Bourgeous
 */
#include "vis.h"

// Swap dataset buffers (new becomes current, current becomes new), and grow
// the new/incoming buffer to at least the size of the current buffer.
static void swap_data_buffers(void)
{
	vis_push_dataset(&vis_state.new_data, &vis_state.current_data);
}

// Add a new point to the dataset
static void add_datapoint(char *line)
{
	if(vis_grow_dataset(&vis_state.new_data, 1)) {
		return;
	}

	struct point *p = &vis_state.new_data.points[vis_state.new_data.num_valid_points];
	struct datapoint *point = &p->p;

	int count = sscanf(line, "DATA %f %f %f %f %f %f %f %d\n",
			&point->x, &point->y, &point->z,
			&point->r, &point->g, &point->b, &point->a,
			&point->disconnect);
	if(count != 8) {
		ERROR_OUT("Invalid data line: %s\n", line);
		return;
	}

	point->z = -point->z; // data uses positive Z, viewport is set up to use negative Z

	DEBUG_OUT("Received %sconnected point %zd XYZ %.3f, %.3f, %.3f RGBA %.2f, %.2f, %.2f, %.2f\n",
			point->disconnect ? "dis" : "", vis_state.new_data.num_valid_points,
			point->x, point->y, point->z,
			point->r, point->g, point->b, point->a);

	p->point_type = POINT_DATA;

	vis_state.new_data.num_valid_points++;
}

// Add an array of points to the dataset
static void add_points(const struct datapoint *points, size_t count)
{
	if (vis_grow_dataset(&vis_state.new_data, count)) {
		ERROR_OUT("Error allocating memory for %zu points\n", count);
		return;
	}

	// This can't be a single memcpy because datapoint is just one element of a larger union
	struct point *p = &vis_state.new_data.points[vis_state.new_data.num_valid_points];
	for (size_t i = 0; i < count; i++, p++) {
		p->p = points[i];
		p->p.z = -p->p.z; // data uses positive Z, viewport is set up to use negative Z
		p->point_type = POINT_DATA;
	}

	vis_state.new_data.num_valid_points += count;
}

// Add binary data to the dataset (this is maybe slightly fragile)
static void add_binary_data(char *line)
{
	struct datapoint *tmpbuf = NULL;
	size_t numpoints;

	int count = sscanf(line, "BINDATA %zu\n", &numpoints);
	if(count != 1) {
		ERROR_OUT("Invalid binary data header line: %s\n", line);
		return;
	}

	DEBUG_OUT("Adding %zu binary data points (%zu bytes)\n", numpoints, sizeof(struct datapoint) * numpoints);

	tmpbuf = calloc(numpoints, sizeof(struct datapoint));
	if (tmpbuf == NULL) {
		ERRNO_OUT("Error allocating temporary datapoint buffer for binary read of %zu points\n", numpoints);
		goto error;
	}

	// Reading bytewise rather than itemwise so that a partial read in
	// non-blocking mode does not drop items.
	// TODO: A separate function for reliably reading a number of elements
	// in non-blocking mode would be useful.
	// TODO: Or, a state-based parser would allow us to return from
	// update_layer and resume reading on the next frame, instead of
	// occupying the thread with usleep()
	size_t totalbytes = 0;
	size_t numbytes = numpoints * sizeof(struct datapoint);
	size_t iterations = 0;
	do {
		errno = 0;
		clearerr(vis_state.readfile);
		size_t readbytes = fread(tmpbuf + (totalbytes / sizeof(struct datapoint)), 1, numbytes - totalbytes, vis_state.readfile);
		if (ferror(vis_state.readfile) && errno != EAGAIN && errno != EWOULDBLOCK) {
			ERRNO_OUT("Error reading binary data (%zu bytes read so far, %zu total to read)\n",
					totalbytes, numbytes);
			break;
		}

		if (readbytes > 0 && readbytes != numbytes - totalbytes) {
			DEBUG_OUT("Partial read: got %zu bytes, expected %zu\n", readbytes, numbytes - totalbytes);
			iterations = 0;
		}
		if (totalbytes != numbytes && readbytes == 0) {
			usleep(10000);
			iterations++;
		}

		totalbytes += readbytes;

		if (iterations > 500) {
			ERROR_OUT("Timed out waiting for binary data with %zu bytes read after %zu iterations\n",
					totalbytes, iterations);
			break;
		}
	} while(totalbytes < numbytes);

	size_t totalpoints = totalbytes / sizeof(struct datapoint);
	DEBUG_OUT("Received %zu binary points of %zu expected\n", totalpoints, numpoints);

	add_points(tmpbuf, totalpoints);

error:
	free(tmpbuf);
}

// Add a new breakpoint to the dataset, with optional point/line size
static void add_break(enum draw_mode mode, char *args) {
	if(vis_grow_dataset(&vis_state.new_data, 1)) {
		return;
	}

	DEBUG_OUT("Received a data break with mode %d and args %s\n", mode, GUARD_NULL(args));

	struct point *p = &vis_state.new_data.points[vis_state.new_data.num_valid_points];

	p->point_type = POINT_BREAK;
	p->b.mode = mode;

	if (args != NULL && strlen(args) > 0 && sscanf(args, "%f", &p->b.thickness) == 1) {
		p->b.thickness = MAX_NUM(0.1, p->b.thickness);
	} else {
		p->b.thickness = -1;
	}

	vis_state.new_data.num_valid_points++;
}

// Add a labeled point.  Mode controls whether the label is connected to the
// data or given its own xyz coordinate.
static void add_label(enum label_mode mode, char *args)
{
	struct label *l = calloc(1, sizeof(struct label));
	if(l == NULL) {
		ERRNO_OUT("Error allocating memory for a new label");
		return;
	}

	l->mode = mode;

	char *text = NULL;
	int count;
	switch(mode) {
		case LABEL_XYZ:
			count = sscanf(args, "%f %f %f %f %f %f %f %f %m[^\n]\n",
					&l->x, &l->y, &l->z,
					&l->r, &l->g, &l->b, &l->a,
					&l->marker,
					&text);
			if (count != 8 && count != 9) {
				ERROR_OUT("Invalid xyz label args: %s\n", args);
				return;
			}
			break;

		case LABEL_INDEX:
		case LABEL_SUBSET:
			count = sscanf(args, "%zd %f %f %f %f %f %m[^\n]\n",
					&l->index,
					&l->r, &l->g, &l->b, &l->a,
					&l->marker,
					&text);
			if (count != 6 && count != 7) {
				ERROR_OUT("Invalid indexed label args: %s\n", args);
				return;
			}

			break;
	}

	if (text == NULL) {
		text = strdup(" ");
	}

	char modifier[20];
	int offset = 0;
	char *ptr = text;
	do {
		count = sscanf(ptr, "!%19[A-Z]%*[ \t\v]%n", modifier, &offset);
		if (count != 1 || offset <= 0) {
			DEBUG_OUT("No more label modifiers; remaining text: '%s'\n", ptr);
			break;
		}

		if (!strcmp(modifier, "CENTER")) {
			DEBUG_OUT("Center modifier; remaining text: '%s'\n", ptr + offset);
			l->center = 1;
		} else if (!strcmp(modifier, "RIGHT")) {
			DEBUG_OUT("Right-alignment modifier; remaining text: '%s'\n", ptr + offset);
			l->right = 1;
		} else if (!strcmp(modifier, "VCENTER")) {
			DEBUG_OUT("Vertical center modifier; remaining text: '%s'\n", ptr + offset);
			l->vcenter = 1;
		} else if (!strcmp(modifier, "BOTTOM")) {
			DEBUG_OUT("Vertical bottom modifier; remaining text: '%s'\n", ptr + offset);
			l->bottom = 1;
		} else if (!strcmp(modifier, "SHADOW")) {
			DEBUG_OUT("Shadow modifier; remaining text: '%s'\n", ptr + offset);
			l->shadow = 1;
		} else if (!strcmp(modifier, "ROTATE")) {
			DEBUG_OUT("Rotation modifier; remaining text: '%s'\n", ptr + offset);
			l->rotate = 1;
		} else if (!strcmp(modifier, "SMALL")) {
			l->small = 1;
		} else if (!strcmp(modifier, "LARGE")) {
			l->large = 1;
		} else if (!strcmp(modifier, "FIXED") || !strcmp(modifier, "MONO")) {
			l->mono = 1;
		} else {
			DEBUG_OUT("Invalid label modifier '%s'; stopping\n", modifier);
			break;
		}

		ptr += offset;
	} while (*ptr);

	l->text = strdup(ptr);
	if (l->text == NULL) {
		ERRNO_OUT("Error copying text for label");
		free(text);
		free(l);
		return;
	}

	l->z = -l->z; // data uses positive Z, viewport is set up to use negative Z

	vis_add_label(&vis_state.new_data, l);

	free(text);
}

static enum grid_mode parse_grid_mode(char *s)
{
	if (CHECK_NULL(s)) {
		return GRID_INIT;
	} else if (!strcmp(s, "DEFAULT")) {
		return GRID_DEFAULT;
	} else if (!strcmp(s, "CUBE")) {
		return GRID_CUBE;
	} else if (!strcmp(s, "PLANE")) {
		return GRID_PLANE;
	} else if (!strcmp(s, "WALL")) {
		return GRID_WALL;
	} else if (!strcmp(s, "POLAR")) {
		return GRID_POLAR;
	} else if (!strcmp(s, "OFF") || !strcmp(s, "NONE")) {
		return GRID_NONE;
	}

	return MAX_NUM(GRID_FIRST, MIN_NUM(GRID_LAST, atoi(s)));
}

// Returns negative for error, zero for normal parsing, positive for reset
// (don't preserve color)
static int parse_grid(char *args, struct grid *g)
{
	vis_reset_grid(g);

	if (args == NULL) {
		ERROR_OUT("Missing axes arguments\n");
		return -1;
	}

	if (!strcmp(args, "RESET\n")) {
		return 1;
	}

	char *grid_mode_str = NULL;
	int count = sscanf(args, "%m[A-Z0-9] %f %f %f %f %f %f %f %f %f %f %f %f %d %d %d %d %d %d %f %f %d",
			&grid_mode_str,
			&g->xmin, &g->xcenter, &g->xmax, &g->xstep,
			&g->ymin, &g->ycenter, &g->ymax, &g->ystep,
			&g->zmin, &g->zcenter, &g->zmax, &g->zstep,
			&g->left_wall, &g->right_wall,
			&g->back_wall, &g->front_wall,
			&g->bottom_wall, &g->top_wall,
			&g->alpha, &g->line_size,
			&g->hidden_lines
			);

	g->mode = parse_grid_mode(grid_mode_str);
	free(grid_mode_str);

	if (count == 1) {
		// Grid type specified; all else at defaults
		return 0;
	} else if (count < 19 || count > 22) {
		ERROR_OUT("Invalid grid parameters (read %d of 19 to 22 parameters): '%s'\n", count, args);
		return -1;
	}

	if (g->line_size < 1) {
		g->line_size = 1;
	}

	// Clients expect positive Z to go into the screen
	float zmin = g->zmin;
	g->zmin = -g->zmax;
	g->zcenter = -g->zcenter;
	g->zmax = -zmin;

	return 0;
}

static void add_grid(char *args)
{
	// Having every single datapoint allocate enough space for a grid
	// wastes some space, but makes the memory management easier.  One
	// option might be creating a "plot" or "dataset" structure that has a
	// single grid and axes, and associated data points (this has now been
	// done, but inline grids are still possible).
	if (vis_grow_dataset(&vis_state.new_data, 1)) {
		return;
	}

	struct point *p = &vis_state.new_data.points[vis_state.new_data.num_valid_points];
	struct grid *g = &p->g;

	p->point_type = POINT_GRID;

	if (parse_grid(args, &p->g) < 0) {
		return;
	}

	DEBUG_OUT("Added new grid at index %zu\n", vis_state.new_data.num_valid_points);
	vis_debug_grid(g, 0);

	vis_state.new_data.has_grid = 1;

	vis_state.new_data.num_valid_points++;
}

static enum axes_mode parse_axes_mode(char *s)
{
	if (CHECK_NULL(s)) {
		return AXES_INIT;
	} else if (!strcmp(s, "DEFAULT")) {
		return AXES_DEFAULT;
	} else if (!strcmp(s, "NORMAL")) {
		return AXES_NORMAL;
	} else if (!strcmp(s, "WALL")) {
		return AXES_WALL;
	} else if (!strcmp(s, "OFF") || !strcmp(s, "NONE")) {
		return AXES_NONE;
	}

	return MAX_NUM(AXES_FIRST, MIN_NUM(AXES_LAST, atoi(s)));
}

// Returns negative for error, zero for normal, positive for reset.
static int parse_axes(char *args, struct axes *a)
{
	vis_reset_axes(a);

	if (args == NULL) {
		ERROR_OUT("Missing axes arguments\n");
		return -1;
	}

	if (!strcmp(args, "RESET\n")) {
		return 1;
	}

	// TODO: Allow changing the label
	char *axes_mode_str = NULL;
	int count = sscanf(args, "%m[A-Z0-9] %f %f %f %f %f %f %f %f %f %f %f %f %d %d %d %f %15s %15s %15s %d\n",
			&axes_mode_str,
			&a->xmin, &a->xcenter, &a->xmax, &a->xstep,
			&a->ymin, &a->ycenter, &a->ymax, &a->ystep,
			&a->zmin, &a->zcenter, &a->zmax, &a->zstep,
			&a->x_axis, &a->y_axis, &a->z_axis,
			&a->alpha,
			a->x_label, a->y_label, a->z_label,
			&a->hidden_lines
			);

	a->mode = parse_axes_mode(axes_mode_str);
	free(axes_mode_str);

	if (count == 1) {
		// Mode specified, parameters at defaults
		return 0;
	}
	if (count < 16 || count > 21) {
		ERROR_OUT("Invalid axes parameters (read %d of 16 to 21 parameters): '%s'\n", count, args);
		return -1;
	}

	// Clients expect positive Z to go into the screen
	float zmin = a->zmin;
	a->zmin = -a->zmax;
	a->zcenter = -a->zcenter;
	a->zmax = -zmin;

	return 0;
}

static void add_axes(char *args)
{
	if (vis_grow_dataset(&vis_state.new_data, 1)) {
		return;
	}

	struct point *p = &vis_state.new_data.points[vis_state.new_data.num_valid_points];
	struct axes *a = &p->a;

	p->point_type = POINT_AXES;

	if (parse_axes(args, &p->a) < 0) {
		return;
	}

	DEBUG_OUT("Added new axes at index %zu\n", vis_state.new_data.num_valid_points);
	vis_debug_axes(a, 0);

	vis_state.new_data.has_axes = 1;

	vis_state.new_data.num_valid_points++;
}

static void set_camera(char *line)
{
	float x, y, yspan, xr, yr, zr;

	int count = sscanf(line, "CAMERA %f %f %f %f %f %f\n",
			&x, &y, &yspan, &xr, &yr, &zr);
	if (count != 6) {
		ERROR_OUT("Invalid camera movement line (read %d of 6 parameters): %s\n", count, line);
		return;
	}

	vis_set_camera_pos(&vis_state.camera, x, y, yspan);
	vis_set_camera_rot(&vis_state.camera, xr, yr, zr);

	vis_state.camera.orig.xtrans = x;
	vis_state.camera.orig.ytrans = y;
	vis_state.camera.orig.yspan = yspan;
	vis_state.camera.orig.xrot = xr;
	vis_state.camera.orig.yrot = yr;
	vis_state.camera.orig.zrot = zr;
}

static void spin_camera(char *line)
{
	int xr, yr, zr;

	int count = sscanf(line, "SPIN %d %d %d\n", &xr, &yr, &zr);
	if (count != 3) {
		ERROR_OUT("Invalid camera spinning line (read %d of 3 parameters): %s\n", count, line);
		return;
	}

	vis_set_camera_spin(&vis_state.camera, xr, yr, zr);
}

static void move_dataset(struct dataset *data, int relative, char *args)
{
	float x, y, z;

	int count = sscanf(args, "%f %f %f", &x, &y, &z);
	if (count != 3) {
		ERROR_OUT("Invalid dataset movement arguments (read %d of 3 parameters): '%s'\n", count, args);
		return;
	}

	vis_move_dataset(data, relative, x, y, z);
}

static void scale_dataset(struct dataset *data, int relative, char *args)
{
	float x, y, z;

	int count = sscanf(args, "%f %f %f", &x, &y, &z);
	if (count != 3) {
		ERROR_OUT("Invalid dataset scaling arguments (read %d of 3 parameters): '%s'\n", count, args);
		return;
	}

	vis_scale_dataset(data, relative, x, y, z);
}

static void rotate_dataset(struct dataset *data, int relative, char *args)
{
	float x, y, z;
	int immediate = 0;

	int count = sscanf(args, "%f %f %f %d", &x, &y, &z, &immediate);
	if (count != 3 && count != 4) {
		ERROR_OUT("Invalid dataset rotation arguments (read %d of 3 or 4 parameters): '%s'\n", count, args);
		return;
	}

	vis_rotate_dataset(data, relative, !!immediate, x, y, z);
}

static void pre_rotate_dataset(struct dataset *data, char *args)
{
	float x, y, z;
	int immediate = 0;

	int count = sscanf(args, "%f %f %f %d", &x, &y, &z, &immediate);
	if (count != 3 && count != 4) {
		ERROR_OUT("Invalid dataset pre-rotation arguments (read %d of 3 or 4 parameters): '%s'\n", count, args);
		return;
	}

	vis_pre_rotate_dataset(data, !!immediate, x, y, z);
}

// Per-point offset added once for each point displayed
static void set_dataset_offset(struct dataset *data, char *args)
{
	int incr;
	float x, y, z;

	int count = sscanf(args, "%u %f %f %f", &incr, &x, &y, &z);
	if (count != 4) {
		ERROR_OUT("Invalid dataset rotation arguments (read %d of 4 parameters): '%s'\n", count, args);
		return;
	}

	vis_set_dataset_offset(data, incr, x, y, -z);
}

static void set_dataset_vectors(struct dataset *data, char *args)
{
	char axis_name;
	ssize_t offset, interval;
	float thickness = -1;

	int count = sscanf(args, "%c %zd %zd %f", &axis_name, &offset, &interval, &thickness);
	if (count != 3 && count != 4) {
		ERROR_OUT("Invalid dataset vectors arguments (read %d of 3-4 parameters): '%s'\n", count, args);
		return;
	}

	enum vector_axis axis;
	switch(axis_name) {
		case 'X':
		case 'x':
			axis = VECTOR_X_AXIS;
			break;

		case 'Y':
		case 'y':
			axis = VECTOR_Y_AXIS;
			break;

		case 'Z':
		case 'z':
			axis = VECTOR_Z_AXIS;
			break;

		default:
			ERROR_OUT("Invalid vector axis: %c\n", axis_name);
			return;
	}

	vis_set_dataset_vectors(data, axis, offset, interval, thickness);
}

static void subset_dataset(struct dataset *data, char *args)
{
	ssize_t start, length;

	int count = sscanf(args, "%zd %zd", &start, &length);
	if (count != 2) {
		ERROR_OUT("Invalid dataset subset arguments (read %d of 2 parameters): '%s'\n", count, args);
		return;
	}

	vis_set_dataset_subset(data, start, length);
}

static enum draw_mode parse_draw_mode(char *mode_str)
{
	enum draw_mode mode;

	if (!strcmp(mode_str, "DEFAULT")) {
		mode = DRAW_DEFAULT;
	} else if (!strcmp(mode_str, "POINTS")) {
		mode = DRAW_POINTS;
	} else if (!strcmp(mode_str, "LINES")) {
		mode = DRAW_LINES;
	} else if (!strcmp(mode_str, "TRIANGLES")) {
		mode = DRAW_TRIANGLES;
	} else if (!strcmp(mode_str, "TRIANGLE_FAN")) {
		mode = DRAW_FAN;
	} else if (!strcmp(mode_str, "QUADS")) {
		mode = DRAW_QUADS;
	} else {
		mode = DRAW_INVALID;
	}

	return mode;
}

static void global_draw_mode(char *args)
{
	enum draw_mode mode = parse_draw_mode(args);

	if (mode == DRAW_INVALID) {
		ERROR_OUT("Invalid global drawing mode: '%s'\n", args);
		return;
	}

	// This is the global default, so it has to be a real drawing mode.
	// Only datasets can point to the global default with DRAW_DEFAULT.
	if (mode == DRAW_DEFAULT) {
		mode = DRAW_POINTS;
	}

	vis_state.default_mode = mode;
}

static void draw_mode(struct dataset *data, char *args)
{
	enum draw_mode mode = parse_draw_mode(args);

	if (mode == DRAW_INVALID) {
		ERROR_OUT("Invalid dataset drawing mode on dataset %d: '%s'\n", data->id, args);
		return;
	}

	vis_set_dataset_draw_mode(data, mode);
}

static void color_mode(struct dataset *data, char *args)
{
	int mode;

	if (!strcmp(args, "NORMAL")) {
		mode = COLOR_NORMAL;
	} else if (!strcmp(args, "HUE")) {
		mode = COLOR_HUE;
	} else if (!strcmp(args, "FADE")) {
		mode = COLOR_FADE;
	} else if (!strcmp(args, "HUE_FADE")) {
		mode = COLOR_HUE_FADE;
	} else if (!strcmp(args, "ALPHA")) {
		mode = COLOR_ALPHA;
	} else if (sscanf(args, "%d", &mode) != 1) {
		ERROR_OUT("Invalid dataset color mode on dataset %d: '%s'\n", data->id, args);
		return;
	}

	vis_set_dataset_color_mode(data, mode);
}

static void depth_func(struct dataset *data, char *args)
{
	GLenum func;
	char func_name[16] = "", clear_str[16] = "";
	unsigned int clear = 0;

	int count = sscanf(
			args,
			"%15[A-Z] %15[A-Z]",
			func_name, clear_str
			);

	if (count == 2) {
	       if (!strcmp(clear_str, "CLEAR")) {
		       clear = 1;
	       } else {
		       ERROR_OUT("Invalid clear argument (should be \"CLEAR\" or omitted) on dataset %d: '%s'\n", data->id, args);
		       return;
	       }
	}

	if (!strcmp(func_name, "ALWAYS")) {
		func = GL_ALWAYS;
	} else if (!strcmp(func_name, "NEVER")) {
		func = GL_NEVER;
	} else if (!strcmp(func_name, "GREATER")) {
		func = GL_GREATER;
	} else if (!strcmp(func_name, "GEQUAL")) {
		func = GL_GEQUAL;
	} else if (!strcmp(func_name, "EQUAL")) {
		func = GL_EQUAL;
	} else if (!strcmp(func_name, "NOTEQUAL")) {
		func = GL_NOTEQUAL;
	} else if (!strcmp(func_name, "LEQUAL")) {
		func = GL_LEQUAL;
	} else if (!strcmp(func_name, "LESS")) {
		func = GL_LESS;
	} else {
		ERROR_OUT("Invalid depth test function on dataset %d: '%s'\n", data->id, args);
		return;
	}

	vis_set_dataset_depth_func(data, func, clear);
}

static void dataset_grid(struct dataset *data, char *args)
{
	struct grid g;

	int ret = parse_grid(args, &g);
	if (ret < 0) {
		return;
	}

	vis_set_dataset_grid(data, &g, ret == 0);
}

static void dataset_grid_color(struct dataset *data, char *args)
{
	float r, g, b, a;

	int count = sscanf(args, "%f %f %f %f", &r, &g, &b, &a);

	if (count == 3) {
		a = NAN;
	} else if (count < 3 || count > 4) {
		ERROR_OUT("Invalid arguments for dataset %d grid color command: '%s'\n",
				data->id, args);
		return;
	}

	vis_set_dataset_grid_color(data, r, g, b, a);
}

static void dataset_axes(struct dataset *data, char *args)
{
	struct axes a;
	if (parse_axes(args, &a) < 0) {
		return;
	}

	vis_set_dataset_axes(data, &a);
}

// Sets value to 0 for a solitary '-'.
// Sets value to the parsed value for a valid float.
// Leaves value unmodified for an unparseable value.
// Returns 1 on successful parse if present, 0 if not present, or negative on error.
static int parse_clip_optional_float(const char *field_name, char *text, float *value)
{
	if (!strcmp(text, "-")) {
		*value = 0;
		return 0;
	}

	errno = 0;
	float f = strtof(text, NULL);
	if (f == 0 && errno) {
		ERRNO_OUT("Error parsing %s (%s) for dataset clip", field_name, text);
	} else {
		*value = f;
		return 1;
	}

	return -abs(errno);
}

// just for dataset_clip()
#define PARSE_CLIP_FLOAT(clip, field) do { \
	int parse_clip_ret = parse_clip_optional_float(#field, s_ ## field, &clip.field); \
	if (parse_clip_ret < 0) { \
		return; \
	} else { \
		clip.have_##field = parse_clip_ret; \
	} \
} while(0)

// Adds optional clipping planes for the given dataset (in dataset-local coordinates)
// DATASET n CLIP xmin xmax ymin ymax zmin zmax
//
// Any plane may be disabled by setting it to '-'
// DATASET n CLIP xmin xmax - - zmin zmax
//
// No arguments to clear clipping:
// DATASET n CLIP
//
// Extra parameter to control label clipping (default off, 1 for on)
// DATASET n CLIP xmin xmax ymin ymax zmin zmax clip_labels
static void dataset_clip(struct dataset *data, char *args)
{
	char s_xmin[32], s_xmax[32];
	char s_ymin[32], s_ymax[32];
	char s_zmin[32], s_zmax[32];
	unsigned int clip_labels = 0;

	int count = sscanf(
			args,
			"%31[0-9.-+eE] %31[0-9.-+eE] %31[0-9.-+eE] %31[0-9.-+eE] %31[0-9.-+eE] %31[0-9.-+eE] %u",
			s_xmin, s_xmax,
			s_ymin, s_ymax,
			s_zmin, s_zmax,
			&clip_labels
			);
	if (count <= 0) {
		vis_reset_dataset_clip(data);
		return;
	} else if (count != 6 && count != 7) {
		ERROR_OUT("Invalid dataset clipping arguments (read %d of 6 or 7 parameters): '%s'\n", count, args);
		return;
	}

	struct clip clip;

	PARSE_CLIP_FLOAT(clip, xmin);
	PARSE_CLIP_FLOAT(clip, xmax);
	PARSE_CLIP_FLOAT(clip, ymin);
	PARSE_CLIP_FLOAT(clip, ymax);
	PARSE_CLIP_FLOAT(clip, zmin);
	PARSE_CLIP_FLOAT(clip, zmax);
	clip.clip_labels = !!clip_labels;

	vis_set_dataset_clip(data, &clip);
}

#undef PARSE_CLIP_FLOAT

static void reparent_dataset(struct dataset *data, char *args)
{
	int id = atoi(args);

	if (id == 0) {
		DEBUG_OUT("Clearing parent of dataset %d\n", data->id);
		vis_set_dataset_parent(data, NULL);
		return;
	}

	if (id == data->id) {
		ERROR_OUT("Cannot set dataset %d as its own parent.\n", data->id);
		return;
	}

	if (id < 0) {
		ERROR_OUT("Cannot set parent of dataset %d to overlay dataset %d.\n", data->id, id);
		return;
	}

	struct dataset *d2 = vis_find_or_create_dataset(id);
	if (d2 == NULL) {
		ERROR_OUT("Unable to find or create parent dataset %d for dataset %d\n", id, data->id);
		return;
	}

	vis_set_dataset_parent(data, d2);
}

static void vis_dataset_command(char *line)
{
	char *command = NULL, *args = NULL;
	int id;

	if (sscanf(line, "%d %ms %m[^\r\n]\n", &id, &command, &args) < 2) {
		ERROR_OUT("Invalid dataset command line: '%s'\n", line);
		return;
	}

	if (id == -1) {
		ERROR_OUT("Invalid dataset ID: %d\n", id);
		return;
	}

	if (args == NULL) {
		args = strdup("");
	}

	DEBUG_OUT("Dataset command: %d %s %s\n", id, command, args);

	// Multi-threading TODO: if only one command can be executed at a time,
	// then there's no need to worry about a dataset being destroyed after
	// finding it but before modifying it.  Otherwise, a recursive dataset
	// list mutex will be needed.  In that case, individual dataset locking
	// is probably not needed.
	struct dataset *data;
	if (id == -100) {
		data = &vis_state.overlay;
	} else {
		data = vis_find_or_create_dataset(id);
	}

	if (data == NULL) {
		ERROR_OUT("Error finding/creating dataset with ID %d\n", id);
	} else if (!strcmp(command, "DESTROY")) {
		if (id == 0) {
			ERROR_OUT("Cannot destroy dataset 0\n");
		} else if (nl_fifo_remove(vis_state.datasets, data)) {
			ERROR_OUT("Error removing dataset %d\n", id);
		} else {
			vis_free_dataset(data);
		}
	} else if (!strcmp(command, "RESET")) {
		vis_reset_dataset(data);
		if (isdigit(args[0]) || args[0] == '-') {
			vis_set_dataset_idle_speed(data, atof(args));
		}
	} else if (!strcmp(command, "CLEAR")) {
		vis_clear_dataset(data);
	} else if (!strcmp(command, "DRAW")) {
		draw_mode(data, args);
	} else if (!strcmp(command, "THICKNESS")) {
		if (args != NULL && strlen(args) > 0) {
			vis_set_dataset_thickness(data, atof(args));
		}
	} else if (!strcmp(command, "STIPPLE")) {
		if (args != NULL) {
			if (!strcmp(args, "ON")) {
				vis_set_dataset_stipple(data, 1);
			} else if (!strcmp(args, "OFF")) {
				vis_set_dataset_stipple(data, 0);
			} else {
				ERROR_OUT("Invalid stipple argument: %s\n", args);
			}
		} else {
			ERROR_OUT("Missing argument to stipple\n");
		}
	} else if (!strcmp(command, "COLOR")) {
		color_mode(data, args);
	} else if (!strcmp(command, "DEPTH")) {
		depth_func(data, args);
	} else if (!strcmp(command, "PUSH")) {
		// Pushes scratch buffer to dataset
		vis_push_dataset(&vis_state.new_data, data);
	} else if (!strcmp(command, "PUSH_POINTS")) {
		// Push only scratch buffer's points to dataset
		vis_push_dataset_points(&vis_state.new_data, data);
	} else if (!strcmp(command, "PUSH_LABELS")) {
		// Pushes only scratch buffer's labels to dataset
		vis_push_dataset_labels(&vis_state.new_data, data);
	} else if (!strcmp(command, "PULL")) {
		// Pulls dataset into scratch buffer
		// TODO: maybe options to pull a subset?  and/or to append that
		// subset to existing data in the scratch buffer?
		vis_copy_dataset(data, &vis_state.new_data);
	} else if (!strcmp(command, "SHOW")) {
		if (args != NULL && strlen(args) > 0) {
			vis_set_dataset_visible(data, atof(args));
		} else {
			vis_set_dataset_visible(data, 1);
		}
	} else if (!strcmp(command, "HIDE")) {
		vis_set_dataset_visible(data, 0);
	} else if (!strcmp(command, "GRID")) {
		dataset_grid(data, args);
	} else if (!strcmp(command, "GRID_COLOR")) {
		dataset_grid_color(data, args);
	} else if (!strcmp(command, "AXES")) {
		dataset_axes(data, args);
	} else if (!strcmp(command, "DEBUG")) {
		vis_debug_dataset(data, 1, 0);
		vis_debug_grid(&data->grid, 1);
		vis_debug_axes(&data->axes, 1);
		data->debug_next = 1;
	} else if (!strcmp(command, "OFFSET")) {
		set_dataset_offset(data, args);
	} else if (!strcmp(command, "VECTORS")) {
		set_dataset_vectors(data, args);
	} else if (!strcmp(command, "HOME")) {
		vis_reset_dataset_transform(data);
	} else if (!strcmp(command, "JUMP")) {
		// TODO: A "bump" or "perturb" or "jiggle" command would be cool; basically
		// inject some value (random or controlled) into the smoothed output and let the
		// exponential filter return the dataset to its position.  This idea came while
		// listening to music and toggling back and forth between ROT 0 0 0 and ROT 180
		// 180 180 or ROT 0 180 0 and ROT 180 0 180 on a dataset with the beat.
		//
		// Could also be interesting to allow "dragging" or "pushing" a dataset away
		// from its natural resting state and then releasing it, kind of like stretching
		// and then letting go of a rubber sheet
		vis_jump_dataset(data);
	} else if (!strcmp(command, "POS")) {
		move_dataset(data, 0, args);
	} else if (!strcmp(command, "MOVE")) {
		move_dataset(data, 1, args);
	} else if (!strcmp(command, "SIZE")) {
		scale_dataset(data, 0, args);
	} else if (!strcmp(command, "SCALE")) {
		scale_dataset(data, 1, args);
	} else if (!strcmp(command, "ROT")) {
		rotate_dataset(data, 0, args);
	} else if (!strcmp(command, "PRE_ROT")) {
		pre_rotate_dataset(data, args);
	} else if (!strcmp(command, "TURN")) {
		rotate_dataset(data, 1, args);
	} else if (!strcmp(command, "SUBSET")) {
		subset_dataset(data, args);
	} else if (!strcmp(command, "CLIP")) {
		dataset_clip(data, args);
	} else if (!strcmp(command, "APPEND")) {
		vis_append_dataset(&vis_state.new_data, data);
	} else if (!strcmp(command, "APPEND_SHIFT")) {
		vis_append_shift_dataset(&vis_state.new_data, data);
	} else if (!strcmp(command, "APPEND_LABELS")) {
		vis_concat_dataset_labels(&vis_state.new_data, data, 0, 0);
	} else if (!strcmp(command, "APPEND_SHIFT_LABELS")) {
		vis_concat_dataset_labels(&vis_state.new_data, data, 0, 1);
	} else if (!strcmp(command, "PREPEND")) {
		vis_prepend_dataset(&vis_state.new_data, data);
	} else if (!strcmp(command, "PREPEND_SHIFT")) {
		vis_prepend_shift_dataset(&vis_state.new_data, data);
	} else if (!strcmp(command, "PREPEND_LABELS")) {
		vis_concat_dataset_labels(&vis_state.new_data, data, 1, 0);
	} else if (!strcmp(command, "PREPEND_SHIFT_LABELS")) {
		vis_concat_dataset_labels(&vis_state.new_data, data, 1, 1);
	} else if (!strcmp(command, "REMOVE_START")) {
		if (args != NULL && strlen(args) > 0) {
			vis_dataset_remove_start(data, strtoul(args, NULL, 10));
		}
	} else if (!strcmp(command, "REMOVE_END")) {
		if (args != NULL && strlen(args) > 0) {
			vis_dataset_remove_end(data, strtoul(args, NULL, 10));
		}
	} else if (!strcmp(command, "PARENT")) {
		reparent_dataset(data, args);
	// TODO: Maybe a command to replace a specified range of points?
	} else {
		ERROR_OUT("Unsupported dataset command '%s' on id '%d' with args '%s'\n", command, id, args);
	}

	free(command);
	free(args);
}

/*
 * Runs one command, which must end with a newline.  Returns 0 if a frame should
 * be drawn before running more commands.
 */
static int run_command(char *line, ssize_t linelen)
{
	int keep_reading = 1;
	char *command = NULL, *args = NULL;

	if(!nl_strstart(line, "#")) {
		// Comment
		DEBUG_OUT("Comment line: '%s'\n", line);
	} else if(line[0] == 0 || line[0] == '\r' || line[0] == '\n') {
		// Blank line to ignore
	} else {
		if (sscanf(line, "%ms %m[^\r\n]\n", &command, &args) < 1) {
			ERROR_OUT("Invalid command line (or other error reading line): '%s'\n", line);
		}

		if (command == NULL) {
			command = strdup("");
			if (command == NULL) {
				ERRNO_OUT("Error duplicating empty string for command");
				free(args);
				return 1;
			}
		}

		if(!strcmp(line, "CLEAR\n")) {
			vis_clear_dataset(&vis_state.new_data);
		} else if(!strcmp(line, "RESET\n")) {
			// Clear data and go back to empty state animation
			// TODO this should probably be in a globally accessible shared reset function
			INFO_OUT("Clearing visualization data\n");
			vis_reset_dataset(&vis_state.current_data);
			vis_reset_dataset(&vis_state.new_data);
			vis_clear_dataset(&vis_state.overlay);
			vis_set_dataset_axes(&vis_state.overlay, &(struct axes){.mode = AXES_NONE});
			vis_set_dataset_grid(&vis_state.overlay, &(struct grid){.mode = GRID_NONE}, 0);
			vis_reset_dataset_transform(&vis_state.current_data);
			vis_reset_dataset_transform(&vis_state.new_data);
			vis_reset_dataset_transform(&vis_state.overlay);
			vis_set_dataset_draw_mode(&vis_state.current_data, DRAW_DEFAULT);
			vis_set_dataset_draw_mode(&vis_state.overlay, DRAW_DEFAULT);
			vis_clear_datasets();
		} else if(!strcmp(line, "LOCK_FRAMES\n")) {
			INFO_OUT("Switching to frame-locked mode (one frame drawn per dataset)\n");
			vis_state.lock_frames = 1;
		} else if(!strcmp(line, "UNLOCK_FRAMES\n")) {
			INFO_OUT("Disabling frame-locked mode\n");
			vis_state.lock_frames = 0;
		} else if(!strcmp(line, "FRAME\n")) {
			// Render one frame (for use in lock_frames mode)
			if(vis_state.read_enabled < 0) {
				vis_state.read_enabled++;
			}

			keep_reading = 0;
		} else if (!nl_strstart(line, "DELAY ")) {
			// Render N frames without reading new data (maximum of 2400 frames, ~20-40s)
			vis_state.frame_delay = MIN_NUM(MAX_NUM(0, atoi(line + 6)), 2400);
			keep_reading = 0;
		} else if(!nl_strstart(line, "FOV ")) {
			// FIXME: this seems to be setting FOV to twice the given value (FOV 90 causes image to flip)
			// Only save what the command set, so .orig doesn't include changes made
			// by the user.  TODO: the ideal would be to have separate command and UI
			// cameras which get added
			vis_set_camera_fov(&vis_state.camera, atof(line + 4));
			vis_state.camera.orig.fov = vis_state.camera.input.fov;
		} else if(!nl_strstart(line, "CAMERA ")) {
			set_camera(line);
		} else if(!nl_strstart(line, "SPIN ")) {
			spin_camera(line);
		} else if(!nl_strstart(line, "ZOOM ")) {
			vis_set_camera_zoom(&vis_state.camera, -atof(line + 5));
			vis_state.camera.orig.zoom = vis_state.camera.input.zoom;
		} else if(!strcmp(line, "HOME\n")) {
			vis_reset_camera(&vis_state.camera);
		} else if(!nl_strstart(line, "RECORD ")) {
			// Start recording to the given file or fifo under /tmp/
			char *filename = line + 7;
			if (nl_strstart(filename, "/tmp/")) {
				ERROR_OUT("Recording filename must start with /tmp/\n");
			} else if (strstr(filename, "..")) {
				ERROR_OUT("Recording filename must not contain '..'\n");
			} else {
				if (!nl_strend(filename, "\n")) {
					// Remove the trailing newline
					filename[strlen(filename) - 1] = 0;
				}
				INFO_OUT("Recording to '%s'\n", filename);
				start_recording(filename);
			}
		} else if(!strcmp(line, "END_RECORDING\n")) {
			INFO_OUT("Stopping recording.\n");
			end_recording();
		} else if(!strcmp(line, "PNG\n")) {
			INFO_OUT("Saving one PNG image.\n");
			save_next_png();
		} else if(!nl_strstart(line, "DATASET ")) {
			vis_dataset_command(line + 8);
		} else if(!strcmp(line, "DEBUG\n")) {
			INFO_OUT("\e[35m====== DEBUG INFO ======\e[0m\n\n\n");
			struct dataset *d;
			const struct nl_fifo_element *iter = NULL;
			while((d = nl_fifo_next(vis_state.datasets, &iter))) {
				vis_debug_dataset(d, 1, 1);
			}
			INFO_OUT("\e[35m====== END DEBUG INFO ======\e[0m\n\n\n");
		} else if(!nl_strstart(line, "BEGIN ") || !strcmp(line, "BEGIN\n")) {
			// Start a new legacy data set (TODO: remove this when all code has been converted to use DATASET command)
			DEBUG_OUT("Starting new dataset (ignoring size)\n");
			swap_data_buffers();

			if(vis_state.read_enabled < 0) {
				vis_state.read_enabled++;
			}

			// Break to draw at least one frame per dataset (TODO: only in frame-locked mode?)
			keep_reading = 0;
		} else if(!nl_strstart(line, "GRID ")) {
			// Add another grid as a datapoint
			add_grid(line + 5);
		} else if(!nl_strstart(line, "AXES ")) {
			// Add another set of axes as a datapoint
			add_axes(line + 5);
		} else if (!strcmp(command, "DRAW")) {
			// Change global default drawing mode (user can change this with XK_M, see event.c)
			global_draw_mode(args);
		} else if(!strcmp(command, "BREAK")) {
			// Starts a new subset of data using the current drawing mode
			add_break(DRAW_CURRENT, args);
		} else if(!strcmp(command, "NEXT")) {
			// Starts a new subset of data using the default drawing mode
			add_break(DRAW_DEFAULT, args);
		} else if(!strcmp(command, "POINTS")) {
			// Starts a new subset of data using points
			add_break(DRAW_POINTS, args);
		} else if(!strcmp(command, "LINES")) {
			// Starts a new subset of data using line strips
			add_break(DRAW_LINES, args);
		} else if(command && !strcmp(command, "TRIANGLES")) {
			// Starts a new subset of data using triangle strips
			add_break(DRAW_TRIANGLES, args);
		} else if(command && !strcmp(command, "TRIANGLE_FAN")) {
			// Starts a new subset of data using triangle fans
			add_break(DRAW_FAN, args);
		} else if(command && !strcmp(command, "QUADS")) {
			// Starts a new subset of data using quad strips
			add_break(DRAW_QUADS, args);
		} else if(!nl_strstart(line, "LABEL ")) {
			// Add a labeled point
			add_label(LABEL_XYZ, line + 6);
		} else if(!nl_strstart(line, "LABEL_INDEX ")) {
			// Add a labeled absolute indexed data point
			add_label(LABEL_INDEX, line + 12);
		} else if(!nl_strstart(line, "LABEL_SUBSET ")) {
			// Add a labeled relative indexed data point
			add_label(LABEL_SUBSET, line + 13);
		} else if(!nl_strstart(line, "DATA ")) {
			add_datapoint(line);
		} else if(!nl_strstart(line, "BINDATA ")) {
			add_binary_data(line);
		} else if(!strcmp(line, "LOG\n") || !nl_strstart(line, "LOG ")) {
			INFO_OUT("\e[1;33mClient log message: -----------------------------\e[22m\n\t%s\e[0m\n", line + 3);
		} else {
			// Don't send control characters to the terminal
			for (ssize_t i = 0; i < linelen; i++) {
				if (line[i] < 0x20 || line[i] > 0x7e) {
					line[i] = '?';
				}
			}

			ERROR_OUT("Unknown line of %zd bytes:\n'%s'\n", linelen, line);
		}
	}

	free(command);
	free(args);

	return keep_reading;
}

// Runs a command or adds points from vis_queue.c.  Returns the same as run_command.
static int run_queue_item(struct vis_item *item)
{
	int keep_reading = 1;

	if (item->num_points) {
		add_points((const struct datapoint *)item->data, item->num_points);
	} else {
		keep_reading = run_command(item->data, item->bytes - 1);
	}

	free(item);

	return keep_reading;
}

void vis_fifo_read_loop(void)
{
	int frame_wait = 0;

	// TODO: title command?

	errno = 0;
	clearerr(vis_state.readfile);
	vis_state.line[0] = 0;

	// TODO: some helper functions for repeating non-blocking reads might be nice
	// FIXME: getline doesn't actually block waiting for a newline.  can stress test with dd bs=1.
	// should just convert this into a cliserver like knd and run_control_graph
	// TODO: in frame-locked mode, don't allow any further commands until
	// exactly one frame has been drawn (if I/O is moved to a separate
	// thread)
	ssize_t linelen;
	int keep_reading = 1;
	// Without frame locking, leave anything added after this for the next
	// frame, so a fast writer can't stop frames from being drawn.
	size_t queued = vis_queue_count();

	while(keep_reading && vis_state.read_enabled) {
		if (vis_state.lock_frames || queued > 0) {
			struct vis_item *item = vis_queue_take();

			if (item) {
				queued -= queued > 0;
				keep_reading = run_queue_item(item);
				continue;
			}
		}

		errno = 0;
		linelen = getline(&vis_state.line, &vis_state.line_size, vis_state.readfile);
		if (linelen < 0 && !((errno == EAGAIN || errno == EWOULDBLOCK) && vis_state.lock_frames)) {
			break;
		}

		if ((ferror(vis_state.readfile) || errno) && errno != EAGAIN && errno != EWOULDBLOCK) {
			ERRNO_OUT("Error reading a command line");
		}

		keep_reading = run_command(vis_state.line, linelen);

		if (vis_state.lock_frames && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			vis_queue_wait();
			frame_wait++;
			if (frame_wait >= 15000) { // TODO: long timeout first, then short timeouts until we get data again
				WARNING_OUT("Timed out waiting for a new visualization data frame\n");
				keep_reading = 0;
			}

			// Don't make Ctrl-C or GL.stop wait for the timeout
			if (loop_interrupted()) {
				keep_reading = 0;
			}
		}

		// Errno has to be reset; it won't be cleared by fgets
		vis_state.line[0] = 0;
		errno = 0;
		clearerr(vis_state.readfile);
	}
}
