/*
 * Copies the state of the visualization, so Ruby can see what's displayed.
 *
 * Requests go through the same queue as commands.  The window's thread copies
 * the state when it gets to a request, and the thread that asked turns the copy
 * into Ruby objects, since the window's thread can't use Ruby.
 */
#include "vis.h"

#include <numo/narray.h>
#include <ruby/encoding.h>
#include <ruby/thread.h>

#define DEFAULT_TIMEOUT 5

struct dataset_copy {
	struct dataset data; // Pointers in this belong to the original dataset
	int has_parent;
	int parent_id;

	float (*points)[8]; // A row for every point; NANs for points that aren't data
	size_t num_points;
	struct {
		size_t index;
		struct point point;
	} *changes; // Points that aren't data
	size_t num_changes;

	struct label *labels;
	size_t num_labels;
};

struct state_copy {
	uint64_t frame;
	int lock_frames;
	enum draw_mode default_mode;
	struct camera_state camera;
	struct camera_state camera_sum;

	struct dataset_copy scratch;
	size_t num_datasets;
	struct dataset_copy datasets[];
};

struct vis_state_request {
	int refs; // One for the item in the queue, one for the thread that's waiting
	int done;
	int interrupted;
	const struct timespec *deadline; // Only for the thread that's waiting
	struct state_copy *copy; // NULL after done is set means an error
};

// Protects every request
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t answered;

static void free_dataset_copy(struct dataset_copy *copy)
{
	for (size_t i = 0; i < copy->num_labels; i++) {
		free(copy->labels[i].text);
	}
	free(copy->labels);
	free(copy->changes);
	free(copy->points);
}

static void free_state_copy(struct state_copy *copy)
{
	if (copy) {
		free_dataset_copy(&copy->scratch);
		for (size_t i = 0; i < copy->num_datasets; i++) {
			free_dataset_copy(&copy->datasets[i]);
		}
		free(copy);
	}
}

// Returns nonzero if there isn't enough memory.
static int copy_points(struct dataset *data, struct dataset_copy *copy)
{
	size_t count = data->num_valid_points;
	size_t num_changes = 0;
	for (size_t i = 0; i < count; i++) {
		num_changes += data->points[i].point_type != POINT_DATA;
	}

	if (count > 0 && !(copy->points = malloc(count * sizeof(copy->points[0])))) {
		return -1;
	}
	if (num_changes > 0 && !(copy->changes = malloc(num_changes * sizeof(copy->changes[0])))) {
		return -1;
	}
	copy->num_points = count;

	for (size_t i = 0; i < count; i++) {
		const struct point *point = &data->points[i];
		float *out = copy->points[i];

		if (point->point_type == POINT_DATA) {
			const struct datapoint *p = &point->p;
			out[0] = p->x;
			out[1] = p->y;
			out[2] = 0.0f - p->z; // See add_points
			out[3] = p->r;
			out[4] = p->g;
			out[5] = p->b;
			out[6] = p->a;
			out[7] = p->disconnect != 0;
		} else {
			for (int col = 0; col < 8; col++) {
				out[col] = NAN;
			}
			copy->changes[copy->num_changes].index = i;
			copy->changes[copy->num_changes].point = *point;
			copy->num_changes++;
		}
	}

	return 0;
}

// Returns nonzero if there isn't enough memory.
static int copy_labels(struct dataset *data, struct dataset_copy *copy)
{
	if (!data->labels || data->labels->count == 0) {
		return 0;
	}

	if (!(copy->labels = malloc(data->labels->count * sizeof(struct label)))) {
		return -1;
	}

	struct label *label;
	const struct nl_fifo_element *iter = NULL;
	while ((label = nl_fifo_next(data->labels, &iter))) {
		char *text = strdup(label->text);
		if (!text) {
			return -1;
		}

		copy->labels[copy->num_labels] = *label;
		copy->labels[copy->num_labels].text = text;
		copy->num_labels++;
	}

	return 0;
}

// Returns nonzero if there isn't enough memory.
static int copy_dataset(struct dataset *data, struct dataset_copy *copy)
{
	// No locking because only this thread changes datasets
	memcpy(&copy->data, data, sizeof(struct dataset));

	if (data->parent) {
		copy->has_parent = 1;
		copy->parent_id = data->parent->id;
	}

	return copy_points(data, copy) || copy_labels(data, copy);
}

// Returns a copy for free_state_copy, or NULL if there isn't enough memory.  Only
// for the window's thread.
static struct state_copy *copy_state(void)
{
	// One more for the overlay
	size_t count = vis_state.datasets->count + 1;
	struct state_copy *copy = calloc(1, sizeof(struct state_copy) + count * sizeof(struct dataset_copy));
	if (!copy) {
		return NULL;
	}

	copy->frame = vis_state.frame;
	copy->lock_frames = vis_state.lock_frames;
	copy->default_mode = vis_state.default_mode;
	copy->camera = vis_state.camera.input;
	copy->camera_sum = vis_state.camera.sum;

	// Set before copying so an error frees everything that was copied
	copy->num_datasets = count;

	int error = copy_dataset(&vis_state.new_data, &copy->scratch);
	error = error || copy_dataset(&vis_state.overlay, &copy->datasets[0]);

	size_t i = 1;
	struct dataset *data;
	const struct nl_fifo_element *iter = NULL;
	while (!error && (data = nl_fifo_next(vis_state.datasets, &iter))) {
		error = copy_dataset(data, &copy->datasets[i++]);
	}

	if (error) {
		free_state_copy(copy);
		return NULL;
	}

	return copy;
}

static void init_cond(void)
{
	// Deadlines shouldn't change if the time of day does.
	pthread_condattr_t attr;
	pthread_condattr_init(&attr);
	pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
	pthread_cond_init(&answered, &attr);
	pthread_condattr_destroy(&attr);
}

static void release_request(struct vis_state_request *request)
{
	pthread_mutex_lock(&lock);
	int refs = --request->refs;
	pthread_mutex_unlock(&lock);

	if (refs == 0) {
		free_state_copy(request->copy);
		free(request);
	}
}

static void finish_request(struct vis_state_request *request, struct state_copy *copy)
{
	pthread_mutex_lock(&lock);
	request->copy = copy;
	request->done = 1;
	pthread_cond_broadcast(&answered);
	pthread_mutex_unlock(&lock);

	release_request(request);
}

// Called by the window's thread when it gets to the request.
void vis_answer_state_request(struct vis_state_request *request)
{
	pthread_mutex_lock(&lock);
	int wanted = request->refs > 1;
	pthread_mutex_unlock(&lock);

	finish_request(request, wanted ? copy_state() : NULL);
}

// Called if the request is removed from the queue instead.
void vis_cancel_state_request(struct vis_state_request *request)
{
	finish_request(request, NULL);
}

enum wait_result { WAIT_INTERRUPTED, WAIT_ANSWERED, WAIT_TIMED_OUT };

static void *wait_for_answer(void *data)
{
	struct vis_state_request *request = data;
	int timed_out = 0;

	pthread_mutex_lock(&lock);
	while (!request->done && !request->interrupted && !timed_out) {
		if (request->deadline) {
			timed_out = pthread_cond_timedwait(&answered, &lock, request->deadline) == ETIMEDOUT;
		} else {
			pthread_cond_wait(&answered, &lock);
		}
	}
	enum wait_result result = request->done ? WAIT_ANSWERED : timed_out ? WAIT_TIMED_OUT : WAIT_INTERRUPTED;
	request->interrupted = 0;
	pthread_mutex_unlock(&lock);

	return (void *)result;
}

static void interrupt_wait(void *data)
{
	struct vis_state_request *request = data;

	pthread_mutex_lock(&lock);
	request->interrupted = 1;
	pthread_cond_broadcast(&answered);
	pthread_mutex_unlock(&lock);
}

// Conversion to Ruby /////////////////////////////////////////////////////////

static void set(VALUE hash, const char *name, VALUE value)
{
	rb_hash_aset(hash, ID2SYM(rb_intern(name)), value);
}

static VALUE symbol(const char *name)
{
	return ID2SYM(rb_intern(name));
}

static VALUE boolean(int value)
{
	return value ? Qtrue : Qfalse;
}

static VALUE floats(int count, const float *values)
{
	VALUE array = rb_ary_new_capa(count);
	for (int i = 0; i < count; i++) {
		rb_ary_push(array, DBL2NUM(values[i]));
	}
	return array;
}

#define FLOATS(...) floats(sizeof((float[]){ __VA_ARGS__ }) / sizeof(float), (float[]){ __VA_ARGS__ })

// The display uses the opposite Z direction from commands.  Subtracting instead
// of negating avoids returning -0.0.
#define FLIP(z) (0.0f - (z))

static VALUE draw_mode_symbol(enum draw_mode mode)
{
	switch (mode) {
		case DRAW_CURRENT: return symbol("current");
		case DRAW_DEFAULT: return symbol("default");
		case DRAW_POINTS: return symbol("points");
		case DRAW_LINES: return symbol("lines");
		case DRAW_TRIANGLES: return symbol("triangles");
		case DRAW_FAN: return symbol("triangle_fan");
		case DRAW_QUADS: return symbol("quads");
		case DRAW_INVALID: break;
	}

	return Qnil;
}

static VALUE color_mode_value(enum color_mode mode)
{
	switch (mode) {
		case COLOR_NORMAL: return symbol("normal");
		case COLOR_HUE: return symbol("hue");
		case COLOR_FADE: return symbol("fade");
		case COLOR_HUE_FADE: return symbol("hue_fade");
		case COLOR_ALPHA: return symbol("alpha");
	}

	return INT2NUM(mode); // Other combinations
}

static VALUE depth_symbol(GLenum func)
{
	switch (func) {
		case GL_ALWAYS: return symbol("always");
		case GL_NEVER: return symbol("never");
		case GL_GREATER: return symbol("greater");
		case GL_GEQUAL: return symbol("gequal");
		case GL_EQUAL: return symbol("equal");
		case GL_NOTEQUAL: return symbol("notequal");
		case GL_LEQUAL: return symbol("lequal");
		case GL_LESS: return symbol("less");
	}

	return Qnil;
}

static VALUE grid_hash(const struct grid *g)
{
	static const char * const modes[] = { "cube", "plane", "wall", "polar", "none" };

	VALUE walls = rb_ary_new();
	if (g->left_wall) { rb_ary_push(walls, symbol("left")); }
	if (g->right_wall) { rb_ary_push(walls, symbol("right")); }
	if (g->back_wall) { rb_ary_push(walls, symbol("back")); }
	if (g->front_wall) { rb_ary_push(walls, symbol("front")); }
	if (g->bottom_wall) { rb_ary_push(walls, symbol("bottom")); }
	if (g->top_wall) { rb_ary_push(walls, symbol("top")); }

	VALUE hash = rb_hash_new();
	set(hash, "mode", symbol(g->mode == GRID_DEFAULT ? "default" : modes[g->mode]));
	set(hash, "x", FLOATS(g->xmin, g->xcenter, g->xmax, g->xstep));
	set(hash, "y", FLOATS(g->ymin, g->ycenter, g->ymax, g->ystep));
	set(hash, "z", FLOATS(FLIP(g->zmax), FLIP(g->zcenter), FLIP(g->zmin), g->zstep));
	set(hash, "color", FLOATS(g->r, g->g, g->b, g->alpha));
	set(hash, "line_size", DBL2NUM(g->line_size));
	set(hash, "walls", walls);
	set(hash, "hidden_lines", boolean(g->hidden_lines));
	return hash;
}

static VALUE axes_hash(const struct axes *a)
{
	static const char * const modes[] = { "normal", "wall", "none" };

	VALUE visible = rb_ary_new();
	if (a->x_axis) { rb_ary_push(visible, symbol("x")); }
	if (a->y_axis) { rb_ary_push(visible, symbol("y")); }
	if (a->z_axis) { rb_ary_push(visible, symbol("z")); }

	VALUE hash = rb_hash_new();
	set(hash, "mode", symbol(a->mode == AXES_DEFAULT ? "default" : modes[a->mode]));
	set(hash, "x", FLOATS(a->xmin, a->xcenter, a->xmax, a->xstep));
	set(hash, "y", FLOATS(a->ymin, a->ycenter, a->ymax, a->ystep));
	set(hash, "z", FLOATS(FLIP(a->zmax), FLIP(a->zcenter), FLIP(a->zmin), a->zstep));
	set(hash, "alpha", DBL2NUM(a->alpha));
	set(hash, "labels", rb_ary_new_from_args(3,
				rb_str_new_cstr(a->x_label), rb_str_new_cstr(a->y_label), rb_str_new_cstr(a->z_label)));
	set(hash, "visible", visible);
	set(hash, "hidden_lines", boolean(a->hidden_lines));
	return hash;
}

static VALUE label_hash(const struct label *l)
{
	VALUE hash = rb_hash_new();

	// The fonts use ISO-8859-1, with some other symbols from 0x80 to 0x9f
	VALUE text = rb_enc_str_new_cstr(l->text, rb_enc_find("ISO-8859-1"));
	set(hash, "text", rb_str_conv_enc(text, rb_enc_get(text), rb_utf8_encoding()));

	switch (l->mode) {
		case LABEL_XYZ:
			set(hash, "position", FLOATS(l->x, l->y, FLIP(l->z)));
			break;
		case LABEL_INDEX:
			set(hash, "index", SSIZET2NUM(l->index));
			break;
		case LABEL_SUBSET:
			set(hash, "subset_index", SSIZET2NUM(l->index));
			break;
	}

	VALUE style = rb_ary_new();
	if (l->right) { rb_ary_push(style, symbol("right")); }
	if (l->center) { rb_ary_push(style, symbol("center")); }
	if (l->vcenter) { rb_ary_push(style, symbol("vcenter")); }
	if (l->bottom) { rb_ary_push(style, symbol("bottom")); }
	if (l->shadow) { rb_ary_push(style, symbol("shadow")); }
	if (l->rotate) { rb_ary_push(style, symbol("rotate")); }
	if (l->small) { rb_ary_push(style, symbol("small")); }
	if (l->large) { rb_ary_push(style, symbol("large")); }
	if (l->mono) { rb_ary_push(style, symbol("fixed")); }

	set(hash, "color", FLOATS(l->r, l->g, l->b, l->a));
	set(hash, "marker", DBL2NUM(l->marker));
	set(hash, "style", style);
	return hash;
}

static VALUE points_narray(const struct dataset_copy *copy)
{
	VALUE points = rb_narray_new(numo_cSFloat, 2, (size_t[]){ copy->num_points, 8 });
	if (copy->num_points > 0) {
		memcpy(nary_get_pointer_for_write(points), copy->points, copy->num_points * sizeof(copy->points[0]));
	}
	return points;
}

static VALUE changes_hash(const struct dataset_copy *copy)
{
	VALUE hash = rb_hash_new();

	for (size_t i = 0; i < copy->num_changes; i++) {
		const struct point *point = &copy->changes[i].point;
		VALUE change = rb_hash_new();

		if (point->point_type == POINT_GRID) {
			set(change, "grid", grid_hash(&point->g));
		} else if (point->point_type == POINT_AXES) {
			set(change, "axes", axes_hash(&point->a));
		} else {
			set(change, "draw", draw_mode_symbol(point->b.mode));
			set(change, "thickness", point->b.thickness < 0 ? Qnil : DBL2NUM(point->b.thickness));
		}

		rb_hash_aset(hash, SIZET2NUM(copy->changes[i].index), change);
	}

	return hash;
}

static VALUE clip_range(int have_min, float min, int have_max, float max)
{
	return rb_ary_new_from_args(2, have_min ? DBL2NUM(min) : Qnil, have_max ? DBL2NUM(max) : Qnil);
}

static VALUE clip_hash(const struct clip *c)
{
	if (!(c->have_xmin || c->have_xmax || c->have_ymin || c->have_ymax || c->have_zmin || c->have_zmax)) {
		return Qnil;
	}

	VALUE hash = rb_hash_new();
	set(hash, "x", clip_range(c->have_xmin, c->xmin, c->have_xmax, c->xmax));
	set(hash, "y", clip_range(c->have_ymin, c->ymin, c->have_ymax, c->ymax));
	set(hash, "z", clip_range(c->have_zmin, c->zmin, c->have_zmax, c->zmax)); // Not flipped by commands
	set(hash, "labels", boolean(c->clip_labels));
	return hash;
}

static VALUE vectors_hash(const struct dataset *d)
{
	static const char * const axes[] = { "x", "y", "z" };

	if (d->vector_interval <= 0) {
		return Qnil;
	}

	VALUE hash = rb_hash_new();
	set(hash, "axis", symbol(axes[d->vector_axis]));
	set(hash, "offset", SSIZET2NUM(d->vector_offset));
	set(hash, "interval", SSIZET2NUM(d->vector_interval));
	set(hash, "thickness", d->vector_thickness < 1 ? Qnil : DBL2NUM(d->vector_thickness));
	return hash;
}

static VALUE offset_hash(const struct dataset *d)
{
	if (d->xoff == 0 && d->yoff == 0 && d->zoff == 0) {
		return Qnil;
	}

	VALUE hash = rb_hash_new();
	set(hash, "interval", INT2NUM(d->off_incr));
	set(hash, "distance", FLOATS(d->xoff, d->yoff, FLIP(d->zoff)));
	return hash;
}

static VALUE dataset_hash(const struct dataset_copy *copy)
{
	const struct dataset *d = &copy->data;

	VALUE shown = rb_hash_new();
	set(shown, "visible", DBL2NUM(d->s_visible));
	set(shown, "position", FLOATS(d->s_x, d->s_y, FLIP(d->s_z)));
	set(shown, "scale", FLOATS(d->s_xs, d->s_ys, d->s_zs));
	set(shown, "rotation", FLOATS(d->s_xr, d->s_yr, d->s_zr));
	set(shown, "pre_rotation", FLOATS(d->s_pre_xr, d->s_pre_yr, d->s_pre_zr));

	VALUE labels = rb_ary_new_capa(copy->num_labels);
	for (size_t i = 0; i < copy->num_labels; i++) {
		rb_ary_push(labels, label_hash(&copy->labels[i]));
	}

	int has_subset = d->subset_start != 0 || d->subset_length >= 0;

	VALUE hash = rb_hash_new();
	set(hash, "parent", copy->has_parent ? INT2NUM(copy->parent_id) : Qnil);
	set(hash, "visible", DBL2NUM(d->visible));
	set(hash, "position", FLOATS(d->x, d->y, FLIP(d->z)));
	set(hash, "scale", FLOATS(d->xscale, d->yscale, d->zscale));
	set(hash, "rotation", FLOATS(d->xrot, d->yrot, d->zrot));
	set(hash, "pre_rotation", FLOATS(d->pre_xrot, d->pre_yrot, d->pre_zrot));
	set(hash, "shown", shown);
	set(hash, "draw", draw_mode_symbol(d->default_mode));
	set(hash, "thickness", DBL2NUM(d->thickness));
	set(hash, "stipple", boolean(d->stipple));
	set(hash, "color", color_mode_value(d->color_mode));
	set(hash, "depth", depth_symbol(d->depth_func));
	set(hash, "clear_depth", boolean(d->clear_depth));
	set(hash, "idle_speed", DBL2NUM(d->idle_speed));
	set(hash, "subset", has_subset ?
			rb_ary_new_from_args(2, SSIZET2NUM(d->subset_start), SSIZET2NUM(d->subset_length)) : Qnil);
	set(hash, "offset", offset_hash(d));
	set(hash, "vectors", vectors_hash(d));
	set(hash, "clip", clip_hash(&d->clip));
	set(hash, "grid", grid_hash(&d->grid));
	set(hash, "axes", axes_hash(&d->axes));
	set(hash, "labels", labels);
	set(hash, "changes", changes_hash(copy));
	set(hash, "points", points_narray(copy));
	return hash;
}

// The divisor is for averages.
static VALUE camera_hash(const struct camera_state *c, float divisor)
{
	VALUE hash = rb_hash_new();
	set(hash, "position", FLOATS(c->xtrans / divisor, c->ytrans / divisor));
	set(hash, "height", DBL2NUM(c->yspan / divisor));
	set(hash, "rotation", FLOATS(c->xrot / divisor, c->yrot / divisor, c->zrot / divisor));
	set(hash, "spin", FLOATS(c->xrv / divisor, c->yrv / divisor, c->zrv / divisor));
	set(hash, "scale", FLOATS(c->xscale / divisor, c->yscale / divisor, c->zscale / divisor));
	set(hash, "zoom", DBL2NUM(0.0f - c->zoom / divisor)); // See the ZOOM command
	set(hash, "fov", DBL2NUM(c->fov / divisor));
	return hash;
}

static VALUE state_hash(const struct state_copy *copy)
{
	VALUE camera = camera_hash(&copy->camera, 1);
	set(camera, "shown", camera_hash(&copy->camera_sum, CAM_BUF_SIZE));

	VALUE datasets = rb_hash_new();
	for (size_t i = 0; i < copy->num_datasets; i++) {
		rb_hash_aset(datasets, INT2NUM(copy->datasets[i].data.id), dataset_hash(&copy->datasets[i]));
	}

	VALUE hash = rb_hash_new();
	set(hash, "frame", ULL2NUM(copy->frame));
	set(hash, "lock_frames", boolean(copy->lock_frames));
	set(hash, "draw", draw_mode_symbol(copy->default_mode));
	set(hash, "camera", camera);
	set(hash, "datasets", datasets);
	set(hash, "scratch", dataset_hash(&copy->scratch));
	return hash;
}

struct state_args {
	struct vis_queue_write w;
	struct timespec deadline;
	struct vis_state_request *request;
};

static VALUE state_body(VALUE data)
{
	struct state_args *args = (struct state_args *)data;
	struct vis_state_request *request = args->request;

	push_write(&args->w, 0);

	enum wait_result result = args->w.result == VIS_QUEUE_FULL ? WAIT_TIMED_OUT : WAIT_INTERRUPTED;
	while (result == WAIT_INTERRUPTED) {
		result = (enum wait_result)rb_thread_call_without_gvl(wait_for_answer, request, interrupt_wait, request);
	}

	if (result == WAIT_TIMED_OUT) {
		rb_raise(rb_eRuntimeError, "Timed out waiting for the window");
	}
	if (!request->copy) {
		rb_raise(rb_eRuntimeError, "The visualization closed, or ran out of memory");
	}

	return state_hash(request->copy);
}

static VALUE state_ensure(VALUE data)
{
	struct state_args *args = (struct state_args *)data;

	if (args->w.result != VIS_QUEUE_ADDED) {
		vis_queue_free(args->w.first);
	}
	release_request(args->request);

	return Qnil;
}

static VALUE copy_to_hash(VALUE copy)
{
	return state_hash((const struct state_copy *)copy);
}

static VALUE free_copy(VALUE copy)
{
	free_state_copy((struct state_copy *)copy);
	return Qnil;
}

/*
 * call-seq:
 *   state(timeout: 5) -> Hash
 *
 * Returns a copy of what the window is displaying, after it handles everything
 * that was pushed before this.  Any thread can call this.  Raises an error if
 * that takes longer than +:timeout+ seconds (nil to wait forever).
 *
 * In the window's own thread, this returns the current state right away.
 *
 * Values have the same units and directions as in commands, except that a
 * camera's +:spin+ is in degrees per frame.  Things that move gradually have
 * their destination in the main Hash, and their current values in +:shown+.
 *
 * The +:datasets+ Hash is by ID.  -100 is the overlay.  +:scratch+ is the
 * dataset that receives points and labels before a command like DATASET n PUSH.
 *
 * Each dataset's +:points+ is an NArray with the same columns as for push.
 * Breaks, grids, and axes between points use a row of NaNs, so that the indices
 * of labels and subsets match.  Those are described in +:changes+, by row.
 *
 * Example:
 *     FastGL.push('DATASET 1 POS 1 2 3')
 *     FastGL.state[:datasets][1][:position] # => [1.0, 2.0, 3.0]
 */
VALUE ruby_state(int argc, VALUE *argv, __attribute__((__unused__)) VALUE self)
{
	static pthread_once_t once = PTHREAD_ONCE_INIT;
	pthread_once(&once, init_cond);

	VALUE options, timeout = Qundef;
	rb_scan_args(argc, argv, "0:", &options);
	if (!NIL_P(options)) {
		rb_get_kwargs(options, (ID[]){ rb_intern("timeout") }, 0, 1, &timeout);
	}

	if (gl_win.opened && pthread_equal(gl_win.owner, pthread_self())) {
		if (!vis_state.datasets) {
			rb_raise(rb_eRuntimeError, "Visualization was not started");
		}

		struct state_copy *copy = copy_state();
		if (!copy) {
			rb_memerror();
		}
		return rb_ensure(copy_to_hash, (VALUE)copy, free_copy, (VALUE)copy);
	}

	struct state_args args = { 0 };
	if (timeout == Qundef) {
		timeout = INT2FIX(DEFAULT_TIMEOUT);
	}
	if (!NIL_P(timeout)) {
		set_deadline(&args.deadline, timeout);
		args.w.deadline = &args.deadline;
	}

	args.request = calloc(1, sizeof(struct vis_state_request));
	struct vis_item *item = vis_queue_alloc(0, 0);
	if (!args.request || !item) {
		free(args.request);
		free(item);
		rb_memerror();
	}

	args.request->refs = 2;
	args.request->deadline = args.w.deadline;
	item->request = args.request;
	vis_queue_append(&args.w, item);

	return rb_ensure(state_body, (VALUE)&args, state_ensure, (VALUE)&args);
}
