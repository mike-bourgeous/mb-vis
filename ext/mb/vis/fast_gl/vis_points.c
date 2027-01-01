/*
 * Drawing of a dataset's points, as points, lines, triangles, etc.
 *
 * This puts the points into a vertex buffer, with a list of batches to draw from
 * it.  Those are kept until the dataset changes, so that a dataset that stays
 * the same costs almost nothing to draw again.
 */
#include "vis.h"

struct vertex {
	float x, y, z;
	float r, g, b, a;
};

enum batch_type {
	BATCH_VERTICES,
	BATCH_GRID,
	BATCH_AXES,
};

// Something to draw with the same settings.  The order matters for alpha
// blending and depth testing.
struct batch {
	enum batch_type type;
	float point_size, line_width;

	// For BATCH_VERTICES
	GLenum mode;
	size_t first_span, num_spans;

	// For others, which point has the grid or axes
	size_t point;
};

// Everything the vertices depend on other than the points.  Compared with
// memcmp, so there must not be any padding.
struct draw_settings {
	ssize_t subset_start, subset_length;
	ssize_t vector_offset, vector_interval;
	float vector_thickness;
	enum vector_axis vector_axis;
	int off_incr;
	float xoff, yoff, zoff;
	enum color_mode color_mode;
	enum draw_mode mode;
	float thickness;
	float alpha, visible;
	int unused;
};
_Static_assert(sizeof(struct draw_settings) == 4 * sizeof(ssize_t) + 12 * sizeof(float), "draw_settings has padding");

struct draw_list {
	int valid;
	struct draw_settings settings;

	GLuint buffer;

	// Ranges of vertices that are connected to each other
	GLint *firsts;
	GLsizei *counts;
	size_t num_spans, max_spans;

	struct batch *batches;
	size_t num_batches, max_batches;

	// Options to leave set after drawing, for the last grid
	float point_size, line_width;
};

// Where vertices are generated, before they are copied to a buffer
static struct vertex *vertices;
static size_t num_vertices, max_vertices;

// Makes room for at least count elements.  Returns nonzero on error.
static int grow(void **array, size_t size, size_t *max, size_t count)
{
	if (count <= *max) {
		return 0;
	}

	size_t new_max = MAX_NUM(count, *max * 2);
	void *new_array = realloc(*array, new_max * size);
	if (new_array == NULL) {
		ERRNO_OUT("Error allocating memory for drawing %zu elements", count);
		return -1;
	}

	*array = new_array;
	*max = new_max;
	return 0;
}

void vis_free_draw_list(struct dataset *data)
{
	if (data->draw_list) {
		glDeleteBuffers(1, &data->draw_list->buffer);
		free(data->draw_list->firsts);
		free(data->draw_list->counts);
		free(data->draw_list->batches);
		free(data->draw_list);
		data->draw_list = NULL;
	}
}

// Frees memory that is shared by all datasets.
void vis_cleanup_points(void)
{
	free(vertices);
	vertices = NULL;
	max_vertices = 0;
}

// Generating batches /////////////////////////////////////////////////////////

// What the next vertices will be drawn with
struct builder {
	struct dataset *data;
	struct draw_list *list;
	GLenum mode;
	float point_size, line_width;
	size_t span_start; // The first vertex since the last break
};

// Returns the batch for the current settings, adding one if necessary.
static struct batch *current_batch(struct builder *b)
{
	struct draw_list *list = b->list;

	if (list->num_batches > 0) {
		struct batch *last = &list->batches[list->num_batches - 1];
		if (last->type == BATCH_VERTICES && last->mode == b->mode &&
				last->point_size == b->point_size && last->line_width == b->line_width) {
			return last;
		}
	}

	if (grow((void **)&list->batches, sizeof(struct batch), &list->max_batches, list->num_batches + 1)) {
		return NULL;
	}

	struct batch *batch = &list->batches[list->num_batches++];
	*batch = (struct batch){
		.type = BATCH_VERTICES,
		.mode = b->mode,
		.point_size = b->point_size,
		.line_width = b->line_width,
		.first_span = list->num_spans,
	};

	return batch;
}

// Ends the current line, strip, etc.
static void end_span(struct builder *b)
{
	struct draw_list *list = b->list;
	size_t start = b->span_start;

	b->span_start = num_vertices;
	if (num_vertices == start) {
		return;
	}

	struct batch *batch = current_batch(b);
	if (batch == NULL) {
		return;
	}

	// Separate points, and pairs of points for GL_LINES, don't need a new span
	if (batch->num_spans > 0 && (b->mode == GL_POINTS || b->mode == GL_LINES) &&
			list->firsts[list->num_spans - 1] + list->counts[list->num_spans - 1] == (GLint)start) {
		list->counts[list->num_spans - 1] += num_vertices - start;
		return;
	}

	size_t max_spans = list->max_spans;
	if (grow((void **)&list->firsts, sizeof(GLint), &max_spans, list->num_spans + 1) ||
			grow((void **)&list->counts, sizeof(GLsizei), &list->max_spans, list->num_spans + 1)) {
		return;
	}

	list->firsts[list->num_spans] = start;
	list->counts[list->num_spans] = num_vertices - start;
	list->num_spans++;
	batch->num_spans++;
}

// Ends the current span, and changes the drawing mode unless mode is
// DRAW_CURRENT.  Pass a negative thickness to use the dataset's.
static void start_mode(struct builder *b, enum draw_mode mode, float thickness)
{
	end_span(b);

	if (mode == DRAW_DEFAULT) {
		b->mode = b->data->default_mode > DRAW_DEFAULT ? b->data->default_mode : vis_state.default_mode;
	} else if (mode != DRAW_CURRENT) {
		b->mode = mode;
	}

	if (thickness < 0) {
		thickness = b->data->thickness;
	}

	// Whole numbers, as in glhtui
	b->point_size = MAX_NUM(0.1, (int)(thickness + 2));
	b->line_width = MAX_NUM(0.1, (int)thickness);
}

static void add_separator(struct builder *b, enum batch_type type, size_t point)
{
	struct draw_list *list = b->list;

	end_span(b);
	if (!grow((void **)&list->batches, sizeof(struct batch), &list->max_batches, list->num_batches + 1)) {
		list->batches[list->num_batches++] = (struct batch){
			.type = type,
			.point_size = b->point_size,
			.line_width = b->line_width,
			.point = point,
		};
	}
	start_mode(b, DRAW_CURRENT, -1);
}

// Adds a line from the vertex to an axis.
// FIXME: Accumulate vectors and draw them at the very end so they work with all drawing modes
// TODO: Draw vectors on the idle/loading animation
static void add_vector(struct builder *b, struct vertex v)
{
	end_span(b);

	GLenum mode = b->mode;
	b->mode = GL_LINES;
	if (b->data->vector_thickness >= 1.0) {
		b->line_width = b->data->vector_thickness;
	}

	struct vertex axis = v;
	if (b->data->vector_axis != VECTOR_X_AXIS) {
		axis.x = 0;
	}
	if (b->data->vector_axis != VECTOR_Y_AXIS) {
		axis.y = 0;
	}
	if (b->data->vector_axis != VECTOR_Z_AXIS) {
		axis.z = 0;
	}

	vertices[num_vertices++] = v;
	vertices[num_vertices++] = axis;
	end_span(b);

	b->mode = mode;
	start_mode(b, DRAW_CURRENT, -1);

	// No way to go back and restore prior state for e.g. TRIANGLE_STRIP or QUADS
	vertices[num_vertices++] = v;
}

// Returns a hue from 0.0 to 1.0 for COLOR_HUE color mode
// Copied from fft_experiment/lib/plot/glhtui.rb in freq_hue()
static float hue_value(size_t index, size_t length)
{
	float hz_per_bin = 24000.0 / length;
	float hz = MAX_NUM(1, index * hz_per_bin);
	float octave = log2f(hz) - 4; // Octave 0 starts at 16Hz
	float hue = octave / 13.0;

	return CLAMP(0.0, 1.0, hue);
}

// Multiplies the base color by a hue derived from the given dataset or subset index and length.
// For COLOR_HUE.
static void apply_hue_color(size_t index, size_t length, float *r_base, float *g_base, float *b_base)
{
	float r = 1, g = 1, b = 1;
	float hue = hue_value(length - index, length);
	hsv_to_rgb(hue, 0.9, 0.9, &r, &g, &b);

	*r_base *= r;
	*g_base *= g;
	*b_base *= b;
}

// Multiplies the base alpha by a fading value from 0 to 1 (index/length).
static void apply_fade(size_t index, size_t length, float *a_base)
{
	float mult = (float)index/(float)(length - 1);
	*a_base *= mult * mult;
}

// Sets start and end to the first and last points to draw (*inclusive*).  The
// start may be negative.  Returns zero if there is nothing to draw.
static int find_subset(struct dataset *data, ssize_t *start, ssize_t *end)
{
	ssize_t last = (ssize_t)data->num_valid_points - 1;

	*start = 0;
	*end = last;

	// TODO: use a separate flag for enabling subsets to allow indefinite
	// subsets (-1 length) that start before 0
	if (vis_dataset_subset_enabled(data)) {
		*start = MIN_NUM(data->subset_start, last);
		if (data->subset_length >= 0 && data->subset_length <= last - *start) {
			*end = *start + data->subset_length - 1;
		}
	}

	return *end >= 0 && *end >= *start;
}

// Generates vertices, spans, and batches for the dataset's points.  Returns
// nonzero on error.
static int build(struct dataset *data, struct draw_list *list, float base_alpha)
{
	num_vertices = 0;
	list->num_spans = 0;
	list->num_batches = 0;

	struct builder b = { .data = data, .list = list };
	start_mode(&b, DRAW_DEFAULT, -1);
	list->point_size = b.point_size;
	list->line_width = b.line_width;

	ssize_t start, end;
	if (!find_subset(data, &start, &end)) {
		return 0;
	}

	size_t length = end - start + 1;
	size_t subset_index = 0;
	float xoff = 0, yoff = 0, zoff = 0;
	int off_incr = 0;

	// Shift everything as if there were blank points before 0
	// TODO: for drawing audio waveforms, it might make more sense to
	// repeat the first point or allow specifying a default.
	if (start < 0) {
		subset_index = -start;
		start = 0;

		int count = subset_index / data->off_incr;
		off_incr = subset_index - count * data->off_incr;
		xoff += data->xoff * count;
		yoff += data->yoff * count;
		zoff += data->zoff * count;
	}

	int has_vectors = data->vector_interval > 0 && data->vector_offset >= 0;

	// Each vector adds up to three vertices
	size_t max = end - start + 1;
	if (grow((void **)&vertices, sizeof(struct vertex), &max_vertices, has_vectors ? max * 4 : max)) {
		return -1;
	}

	// Converting colors is slow, and most datasets use the same color for many points
	float prev_r = NAN, prev_g = NAN, prev_b = NAN;
	float linear_r = 0, linear_g = 0, linear_b = 0;

	for (ssize_t i = start; i <= end; i++) {
		const struct point *point = &data->points[i];

		if (point->point_type != POINT_DATA) {
			if (point->point_type == POINT_BREAK) {
				start_mode(&b, point->b.mode, point->b.thickness);
			} else {
				add_separator(&b, point->point_type == POINT_GRID ? BATCH_GRID : BATCH_AXES, i);
			}

			off_incr = 0;
			xoff = 0;
			yoff = 0;
			zoff = 0;
			continue;
		}

		// Keep the thickness from a break if this is the first point after it
		if (point->p.disconnect && num_vertices > b.span_start) {
			start_mode(&b, DRAW_CURRENT, -1);
		}

		float red = point->p.r, green = point->p.g, blue = point->p.b, alpha = point->p.a;
		if (data->color_mode & COLOR_HUE) {
			apply_hue_color(subset_index, length, &red, &green, &blue);
		}
		if (data->color_mode & COLOR_FADE) {
			apply_fade(subset_index, length, &alpha);
		}

		if (red != prev_r || green != prev_g || blue != prev_b) {
			prev_r = red;
			prev_g = green;
			prev_b = blue;
			linear_r = srgb_gamma(red);
			linear_g = srgb_gamma(green);
			linear_b = srgb_gamma(blue);
		}

		struct vertex v = {
			.x = point->p.x + xoff,
			.y = point->p.y + yoff,
			.z = point->p.z + zoff,
			.r = linear_r,
			.g = linear_g,
			.b = linear_b,
			.a = alpha * base_alpha * data->s_visible,
		};
		vertices[num_vertices++] = v;

		if (has_vectors && subset_index >= (size_t)data->vector_offset &&
				(subset_index - data->vector_offset) % data->vector_interval == 0) {
			add_vector(&b, v);
		}

		off_incr++;
		if (off_incr >= data->off_incr) {
			xoff += data->xoff;
			yoff += data->yoff;
			zoff += data->zoff;
			off_incr = 0;
		}

		subset_index++;
	}

	end_span(&b);
	list->point_size = b.point_size;
	list->line_width = b.line_width;

	return 0;
}

// Drawing ////////////////////////////////////////////////////////////////////

// Enables depth testing and switches the function and mask based on the
// dataset's configured depth function and visibility level.
void vis_set_depth_mode(struct dataset *data)
{
	glEnable(GL_DEPTH_TEST);

	// Poorly compensate for alpha trickery and lack of depth sorting when fading out
	if (data->visible > 0 || data->s_visible > 0.03) {
		glDepthFunc(data->depth_func);
		glDepthMask(GL_TRUE);
	} else {
		glDepthFunc(GL_ALWAYS);
		glDepthMask(GL_FALSE);
	}
}

// Sets options for drawing points.  Drawing a grid changes these.
static void set_options(struct dataset *data, float point_size, float line_width)
{
	vis_set_depth_mode(data);

	if (data->color_mode & COLOR_ALPHA) {
		glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
	} else {
		glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ONE, GL_ONE);
	}

	glPointSize(point_size);
	glLineWidth(line_width);

	glEnable(GL_ALPHA_TEST);
	glAlphaFunc(GL_GEQUAL, 1.0 / 256.0);
}

static void enable_buffer(struct draw_list *list)
{
	glBindBuffer(GL_ARRAY_BUFFER, list->buffer);
	glEnableClientState(GL_VERTEX_ARRAY);
	glEnableClientState(GL_COLOR_ARRAY);
	glVertexPointer(3, GL_FLOAT, sizeof(struct vertex), (void *)offsetof(struct vertex, x));
	glColorPointer(4, GL_FLOAT, sizeof(struct vertex), (void *)offsetof(struct vertex, r));
}

static void disable_buffer(void)
{
	glDisableClientState(GL_COLOR_ARRAY);
	glDisableClientState(GL_VERTEX_ARRAY);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
}

// Updates the vertex buffer and batches if anything changed.  Returns NULL on
// error.
static struct draw_list *update_draw_list(struct dataset *data, float base_alpha)
{
	if (data->draw_list == NULL) {
		if (!(data->draw_list = calloc(1, sizeof(struct draw_list)))) {
			ERRNO_OUT("Error allocating memory for drawing dataset %d", data->id);
			return NULL;
		}
		glGenBuffers(1, &data->draw_list->buffer);
	}

	struct draw_list *list = data->draw_list;
	struct draw_settings settings = {
		.subset_start = data->subset_start,
		.subset_length = data->subset_length,
		.vector_offset = data->vector_offset,
		.vector_interval = data->vector_interval,
		.vector_thickness = data->vector_thickness,
		.vector_axis = data->vector_axis,
		.off_incr = data->off_incr,
		.xoff = data->xoff,
		.yoff = data->yoff,
		.zoff = data->zoff,
		.color_mode = data->color_mode,
		.mode = data->default_mode > DRAW_DEFAULT ? data->default_mode : vis_state.default_mode,
		.thickness = data->thickness,
		.alpha = base_alpha,
		.visible = data->s_visible,
	};

	if (list->valid && !data->points_changed && !memcmp(&settings, &list->settings, sizeof(settings))) {
		return list;
	}

	if (build(data, list, base_alpha)) {
		return NULL;
	}

	// Allocating new storage means not waiting for the GPU to finish with the
	// previous frame
	glBindBuffer(GL_ARRAY_BUFFER, list->buffer);
	glBufferData(GL_ARRAY_BUFFER, num_vertices * sizeof(struct vertex), vertices, GL_DYNAMIC_DRAW);
	glBindBuffer(GL_ARRAY_BUFFER, 0);

	list->settings = settings;
	list->valid = 1;
	data->points_changed = 0;

	return list;
}

// Draws the dataset's points, and any grids and axes that are between them,
// except for the last of each (see current_grid and current_axes).
void vis_draw_points(struct dataset *data, float base_alpha)
{
	struct draw_list *list = update_draw_list(data, base_alpha);
	if (list == NULL) {
		return;
	}

	enable_buffer(list);

	for (size_t i = 0; i < list->num_batches; i++) {
		struct batch *batch = &list->batches[i];

		set_options(data, batch->point_size, batch->line_width);

		if (batch->type == BATCH_VERTICES) {
			glMultiDrawArrays(batch->mode, list->firsts + batch->first_span, list->counts + batch->first_span, batch->num_spans);
			continue;
		}

		// Grids and axes have to be drawn *after* data for hidden lines and
		// z-test to work.
		struct point *point = &data->points[batch->point];
		disable_buffer();

		if (batch->type == BATCH_GRID && vis_state.grid.mode != GRID_NONE) {
			if (data->current_grid) {
				vis_draw_grid_and_axes(data, data->current_grid, NULL, base_alpha);
			}
			data->current_grid = &point->g;
		} else if (batch->type == BATCH_AXES && vis_state.axes.mode != AXES_NONE) {
			if (data->current_axes) {
				vis_draw_grid_and_axes(data, NULL, data->current_axes, base_alpha);
			}
			data->current_axes = &point->a;
		}

		enable_buffer(list);
	}

	disable_buffer();
	set_options(data, list->point_size, list->line_width);
}

// Draws something to show that the dataset exists but has no data yet.
void vis_draw_idle_animation(struct dataset *data, float base_alpha)
{
	set_options(data, MAX_NUM(0.1, (int)(data->thickness + 2)), MAX_NUM(0.1, (int)data->thickness));
	glBegin(data->default_mode > DRAW_DEFAULT ? data->default_mode : vis_state.default_mode);

	float adjusted_frame = data->idle_speed * vis_state.frame * 60.0 / (gl_win.refresh > 0 ? gl_win.refresh : 60.0) + 45.0 * abs(data->id);

	// Subset start and end, *inclusive*
	ssize_t start_point = 0;
	ssize_t end_point = 360;

	if (data->subset_start >= 0) {
		start_point = MIN_NUM(data->subset_start, 360);
	}

	if (data->subset_length >= 0) {
		end_point = MIN_NUM((ssize_t)360, start_point + data->subset_length);
	}

	for(int i = start_point; i <= end_point; i++) {
		float offi = wrap_float((adjusted_frame / 5.0 + i), 360.0);
		float r = (cosf(adjusted_frame + offi * 11 * M_PI / 180) * 0.1 + 0.8) * CLAMP(0, 1, fabs(120 - offi) / 120.0);
		float g = (cosf(adjusted_frame * -0.7 + offi * 7 * M_PI / 180 + 1) * 0.07 + 0.9) * CLAMP(0, 1, fabs(240 - offi) / 120.0);
		float b = (sinf(adjusted_frame * 0.3 + offi * 13 * M_PI / 180) * 0.09 + 0.85) * CLAMP(0, 1, fabs(360 - offi) / 120.0);

		htColor(r, g, b, 0.7 * base_alpha * data->s_visible);
		glVertex3f(
				0.7 * random_float(0.999, 1.001) * cosf(i * M_PI / 180.0) * (0.7 + 0.5 * cosf((-offi * 2 + fmod(adjusted_frame * 3, 360)) * M_PI / 180.0)),
				0.7 * random_float(0.999, 1.001) * sinf(i * M_PI / 180.0) * (0.7 + 0.5 * sinf((-offi * 3 + fmod(adjusted_frame * 2, 360)) * M_PI / 180.0)),
				0.2 + 0.2 * cosf((offi + fmod(adjusted_frame, 360)) * M_PI / 36.0)
			  );
	}
	glEnd();
}
