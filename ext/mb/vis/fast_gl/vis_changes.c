/*
 * FastGL.update_datasets: changes datasets using Ruby values instead of text.
 *
 * Ruby's thread checks and converts each change, and the window's thread applies
 * it later.
 */
#include "vis.h"

// Names ///////////////////////////////////////////////////////////////////////
// These are also used for FastGL.state.

struct vis_name vis_draw_modes[] = {
	{ "default", DRAW_DEFAULT, 0 },
	{ "points", DRAW_POINTS, 0 },
	{ "lines", DRAW_LINES, 0 },
	{ "triangles", DRAW_TRIANGLES, 0 },
	{ "triangle_fan", DRAW_FAN, 0 },
	{ "quads", DRAW_QUADS, 0 },
	{ NULL, 0, 0 }
};

struct vis_name vis_color_modes[] = {
	{ "normal", COLOR_NORMAL, 0 },
	{ "hue", COLOR_HUE, 0 },
	{ "fade", COLOR_FADE, 0 },
	{ "hue_fade", COLOR_HUE_FADE, 0 },
	{ "alpha", COLOR_ALPHA, 0 },
	{ NULL, 0, 0 }
};

struct vis_name vis_depth_funcs[] = {
	{ "always", GL_ALWAYS, 0 },
	{ "never", GL_NEVER, 0 },
	{ "greater", GL_GREATER, 0 },
	{ "gequal", GL_GEQUAL, 0 },
	{ "equal", GL_EQUAL, 0 },
	{ "notequal", GL_NOTEQUAL, 0 },
	{ "lequal", GL_LEQUAL, 0 },
	{ "less", GL_LESS, 0 },
	{ NULL, 0, 0 }
};

struct vis_name vis_axis_names[] = {
	{ "x", VECTOR_X_AXIS, 0 },
	{ "y", VECTOR_Y_AXIS, 0 },
	{ "z", VECTOR_Z_AXIS, 0 },
	{ NULL, 0, 0 }
};

// Values for :jump
static struct vis_name transforms[] = {
	{ "visible", JUMP_VISIBLE, 0 },
	{ "position", JUMP_POSITION, 0 },
	{ "scale", JUMP_SCALE, 0 },
	{ "rotation", JUMP_ROTATION, 0 },
	{ "pre_rotation", JUMP_PRE_ROTATION, 0 },
	{ NULL, 0, 0 }
};

// Returns a Symbol, or nil if the value isn't in the list.
VALUE vis_name_symbol(const struct vis_name *names, int value)
{
	for (; names->name; names++) {
		if (names->value == value) {
			return ID2SYM(names->id);
		}
	}

	return Qnil;
}

// Returns the value for a Symbol, or raises an error.
static int name_value(const struct vis_name *names, VALUE symbol, const char *what)
{
	VALUE list = rb_str_new_cstr("");

	for (const struct vis_name *n = names; n->name; n++) {
		if (RB_SYMBOL_P(symbol) && SYM2ID(symbol) == n->id) {
			return n->value;
		}
		rb_str_catf(list, "%s:%s", n == names ? "" : ", ", n->name);
	}

	rb_raise(rb_eArgError, "Unknown %s %+"PRIsVALUE" (use %"PRIsVALUE")", what, symbol, list);
}

// Changes /////////////////////////////////////////////////////////////////////

static int dataset_id(VALUE dataset);

// A change to a dataset.  A queue item has one or more of these, which are all
// made before drawing the next frame.  Each type of change only uses some fields.
struct dataset_change {
	size_t size; // Including the points, and padding for the next change
	int id;
	void (*apply)(struct dataset *data, const struct dataset_change *change);

	float xyz[3];
	float number;
	int option;
	ssize_t start, length;
	struct clip clip;

	size_t num_points;
	struct datapoint points[];
};

// Reading values from Ruby.  These run in Ruby's thread, and raise errors.

static float read_number(VALUE value, const char *name)
{
	float f = NUM2DBL(value); // Numbers that are too big for a float become infinite
	if (!isfinite(f)) {
		rb_raise(rb_eArgError, "%s must be finite, and fit in a float (got %"PRIsVALUE")", name, value);
	}
	return f;
}

static void read_xyz(struct dataset_change *c, VALUE value, const char *name)
{
	VALUE array = rb_check_array_type(value);
	if (NIL_P(array) || RARRAY_LEN(array) != 3) {
		rb_raise(rb_eArgError, "%s must be an array of x, y, and z (got %+"PRIsVALUE")", name, value);
	}

	for (int i = 0; i < 3; i++) {
		c->xyz[i] = read_number(RARRAY_AREF(array, i), name);
	}
}

static void read_float(struct dataset_change *c, VALUE value, const char *name)
{
	c->number = read_number(value, name);
}

static void read_visible(struct dataset_change *c, VALUE value, const char *name)
{
	c->number = value == Qtrue ? 1 : value == Qfalse ? 0 : read_number(value, name);
}

static void read_boolean(struct dataset_change *c, VALUE value, const char *name)
{
	if (value != Qtrue && value != Qfalse) {
		rb_raise(rb_eArgError, "%s must be true or false (got %+"PRIsVALUE")", name, value);
	}
	c->option = value == Qtrue;
}

// For changes that don't have a value.  This prevents e.g. { clear: false }.
static void read_true(struct dataset_change *c, VALUE value, const char *name)
{
	if (value != Qtrue) {
		rb_raise(rb_eArgError, "%s must be true (got %+"PRIsVALUE")", name, value);
	}
}

static void read_count(struct dataset_change *c, VALUE value, const char *name)
{
	c->length = NUM2SSIZET(value);
	if (c->length < 0) {
		rb_raise(rb_eArgError, "%s can't be negative (got %zd)", name, c->length);
	}
}

static void read_draw(struct dataset_change *c, VALUE value, const char *name)
{
	c->option = name_value(vis_draw_modes, value, "drawing mode");
}

static void read_color(struct dataset_change *c, VALUE value, const char *name)
{
	if (RB_INTEGER_TYPE_P(value)) {
		// Other combinations
		c->option = NUM2INT(value);
		if (c->option < 0 || c->option > (COLOR_HUE_FADE | COLOR_ALPHA)) {
			rb_raise(rb_eArgError, "Unknown color mode %d", c->option);
		}
		return;
	}

	c->option = name_value(vis_color_modes, value, "color mode");
}

static void read_depth(struct dataset_change *c, VALUE value, const char *name)
{
	c->option = name_value(vis_depth_funcs, value, "depth function");
}

static void read_jump(struct dataset_change *c, VALUE value, const char *name)
{
	if (value == Qtrue) {
		c->option = JUMP_ALL;
		return;
	}

	VALUE array = rb_Array(value);
	for (long i = 0; i < RARRAY_LEN(array); i++) {
		c->option |= name_value(transforms, RARRAY_AREF(array, i), "value for jump");
	}
}

static void read_parent(struct dataset_change *c, VALUE value, const char *name)
{
	if (NIL_P(value)) {
		return; // No parent is allowed for any dataset
	}

	c->option = dataset_id(value);
	if (c->option == c->id || c->option <= 0) {
		rb_raise(rb_eArgError, "Dataset %d can't be the parent of dataset %d", c->option, c->id);
	}
	if (c->id <= 0) {
		rb_raise(rb_eArgError, "Dataset %d can't have a parent", c->id);
	}
}

static void read_subset(struct dataset_change *c, VALUE value, const char *name)
{
	c->start = 0;
	c->length = -1;
	if (NIL_P(value)) {
		return;
	}

	VALUE array = rb_check_array_type(value);
	if (NIL_P(array) || RARRAY_LEN(array) != 2) {
		rb_raise(rb_eArgError, "%s must be nil, or an array of start and length (got %+"PRIsVALUE")", name, value);
	}

	c->start = NUM2SSIZET(RARRAY_AREF(array, 0));
	if (!NIL_P(RARRAY_AREF(array, 1))) {
		c->length = NUM2SSIZET(RARRAY_AREF(array, 1));
	}

	// FastGL.state returns -1 for the rest of the points
	if (c->length < -1) {
		rb_raise(rb_eArgError, "%s can't have a negative length (got %zd)", name, c->length);
	}
}

// Gets values from a hash, in the same order as names.  Missing ones are Qundef.
static void read_hash(VALUE hash, const char *name, int required, int optional, const char * const *names, VALUE *values)
{
	ID ids[8];
	for (int i = 0; i < required + optional; i++) {
		ids[i] = rb_intern(names[i]);
	}

	VALUE copy = rb_check_hash_type(hash);
	if (NIL_P(copy)) {
		rb_raise(rb_eArgError, "%s must be nil or a Hash (got %+"PRIsVALUE")", name, hash);
	}

	// This removes the keys it finds, and raises an error for unknown ones
	rb_get_kwargs(rb_hash_dup(copy), ids, required, optional, values);
}

static void read_offset(struct dataset_change *c, VALUE value, const char *name)
{
	c->length = 1;
	if (NIL_P(value)) {
		return;
	}

	VALUE values[2];
	read_hash(value, name, 1, 1, (const char *[]){ "distance", "interval" }, values);
	read_xyz(c, values[0], "distance");

	if (values[1] != Qundef) {
		c->length = NUM2INT(values[1]);
		if (c->length < 1) {
			rb_raise(rb_eArgError, "interval must be at least 1 (got %zd)", c->length);
		}
	}
}

static void read_vectors(struct dataset_change *c, VALUE value, const char *name)
{
	c->length = -1;
	if (NIL_P(value)) {
		return;
	}

	VALUE values[4];
	read_hash(value, name, 1, 3, (const char *[]){ "axis", "interval", "offset", "thickness" }, values);

	c->option = name_value(vis_axis_names, values[0], "axis");
	c->length = values[1] == Qundef ? 1 : NUM2SSIZET(values[1]);
	c->start = values[2] == Qundef ? 0 : NUM2SSIZET(values[2]);
	c->number = values[3] == Qundef || NIL_P(values[3]) ? -1 : read_number(values[3], "thickness");

	if (c->length < 1 || c->start < 0) {
		rb_raise(rb_eArgError, "vectors must have an interval of at least 1, and an offset of at least 0");
	}
}

// Returns nonzero if there's a limit.
static int read_limit(VALUE range, int index, float *out)
{
	VALUE value = RARRAY_AREF(range, index);
	if (NIL_P(value)) {
		return 0;
	}

	*out = read_number(value, "clip");
	return 1;
}

static void read_clip(struct dataset_change *c, VALUE value, const char *name)
{
	if (NIL_P(value)) {
		return;
	}

	VALUE values[4];
	read_hash(value, name, 0, 4, (const char *[]){ "x", "y", "z", "labels" }, values);

	for (int i = 0; i < 3; i++) {
		if (values[i] == Qundef || NIL_P(values[i])) {
			values[i] = rb_ary_new_from_args(2, Qnil, Qnil);
		}

		VALUE array = rb_check_array_type(values[i]);
		if (NIL_P(array) || RARRAY_LEN(array) != 2) {
			rb_raise(rb_eArgError, "clip needs an array of minimum and maximum (got %+"PRIsVALUE")", values[i]);
		}
		values[i] = array;
	}

	c->clip.have_xmin = read_limit(values[0], 0, &c->clip.xmin);
	c->clip.have_xmax = read_limit(values[0], 1, &c->clip.xmax);
	c->clip.have_ymin = read_limit(values[1], 0, &c->clip.ymin);
	c->clip.have_ymax = read_limit(values[1], 1, &c->clip.ymax);

	// The display uses the opposite Z direction (the CLIP command doesn't flip it)
	c->clip.have_zmax = read_limit(values[2], 0, &c->clip.zmax);
	c->clip.have_zmin = read_limit(values[2], 1, &c->clip.zmin);
	c->clip.zmax = -c->clip.zmax;
	c->clip.zmin = -c->clip.zmin;

	c->clip.clip_labels = values[3] != Qundef && RTEST(values[3]);
}

static void read_destroy(struct dataset_change *c, VALUE value, const char *name)
{
	read_true(c, value, name);
	if (c->id == 0 || c->id == VIS_OVERLAY_ID) {
		rb_raise(rb_eArgError, "Dataset %d can't be destroyed", c->id);
	}
}

// Applying changes.  These run in the window's thread, and can't use Ruby.

static void apply_points(struct dataset *data, const struct dataset_change *c)
{
	vis_set_dataset_points(data, c->points, c->num_points);
}

static void apply_append(struct dataset *data, const struct dataset_change *c)
{
	vis_append_points(data, c->points, c->num_points);
}

static void apply_append_shift(struct dataset *data, const struct dataset_change *c)
{
	vis_dataset_remove_start(data, c->num_points);
	vis_append_points(data, c->points, c->num_points);
}

static void apply_prepend(struct dataset *data, const struct dataset_change *c)
{
	vis_prepend_points(data, c->points, c->num_points);
}

static void apply_prepend_shift(struct dataset *data, const struct dataset_change *c)
{
	vis_dataset_remove_end(data, c->num_points);
	vis_prepend_points(data, c->points, c->num_points);
}

static void apply_remove_first(struct dataset *data, const struct dataset_change *c)
{
	vis_dataset_remove_start(data, c->length);
}

static void apply_remove_last(struct dataset *data, const struct dataset_change *c)
{
	vis_dataset_remove_end(data, c->length);
}

static void apply_position(struct dataset *data, const struct dataset_change *c)
{
	vis_move_dataset(data, 0, c->xyz[0], c->xyz[1], c->xyz[2]);
}

static void apply_move(struct dataset *data, const struct dataset_change *c)
{
	vis_move_dataset(data, 1, c->xyz[0], c->xyz[1], c->xyz[2]);
}

static void apply_scale(struct dataset *data, const struct dataset_change *c)
{
	vis_scale_dataset(data, 0, c->xyz[0], c->xyz[1], c->xyz[2]);
}

static void apply_resize(struct dataset *data, const struct dataset_change *c)
{
	vis_scale_dataset(data, 1, c->xyz[0], c->xyz[1], c->xyz[2]);
}

static void apply_rotation(struct dataset *data, const struct dataset_change *c)
{
	vis_rotate_dataset(data, 0, 0, c->xyz[0], c->xyz[1], c->xyz[2]);
}

static void apply_turn(struct dataset *data, const struct dataset_change *c)
{
	vis_rotate_dataset(data, 1, 0, c->xyz[0], c->xyz[1], c->xyz[2]);
}

static void apply_pre_rotation(struct dataset *data, const struct dataset_change *c)
{
	vis_pre_rotate_dataset(data, 0, c->xyz[0], c->xyz[1], c->xyz[2]);
}

static void apply_jump(struct dataset *data, const struct dataset_change *c)
{
	vis_jump_dataset(data, c->option);
}

static void apply_home(struct dataset *data, const struct dataset_change *c)
{
	vis_reset_dataset_transform(data);
}

static void apply_parent(struct dataset *data, const struct dataset_change *c)
{
	if (!c->option) {
		if (data->parent) {
			vis_set_dataset_parent(data, NULL);
		}
		return;
	}

	struct dataset *parent = vis_find_or_create_dataset(c->option);
	if (!parent) {
		return;
	}

	// Datasets in a loop would never be drawn
	for (struct dataset *d = parent; d; d = d->parent) {
		if (d == data) {
			ERROR_OUT("Dataset %d can't be the parent of dataset %d, which it already belongs to\n", parent->id, data->id);
			return;
		}
	}

	vis_set_dataset_parent(data, parent);
}

static void apply_visible(struct dataset *data, const struct dataset_change *c)
{
	vis_set_dataset_visible(data, c->number);
}

static void apply_draw(struct dataset *data, const struct dataset_change *c)
{
	vis_set_dataset_draw_mode(data, c->option);
}

static void apply_thickness(struct dataset *data, const struct dataset_change *c)
{
	vis_set_dataset_thickness(data, c->number);
}

static void apply_stipple(struct dataset *data, const struct dataset_change *c)
{
	vis_set_dataset_stipple(data, c->option);
}

static void apply_color(struct dataset *data, const struct dataset_change *c)
{
	vis_set_dataset_color_mode(data, c->option);
}

static void apply_depth(struct dataset *data, const struct dataset_change *c)
{
	vis_set_dataset_depth_func(data, c->option, data->clear_depth);
}

static void apply_clear_depth(struct dataset *data, const struct dataset_change *c)
{
	vis_set_dataset_depth_func(data, data->depth_func, c->option);
}

static void apply_idle_speed(struct dataset *data, const struct dataset_change *c)
{
	vis_set_dataset_idle_speed(data, c->number);
}

static void apply_subset(struct dataset *data, const struct dataset_change *c)
{
	vis_set_dataset_subset(data, c->start, c->length);
}

static void apply_offset(struct dataset *data, const struct dataset_change *c)
{
	// The display uses the opposite Z direction
	vis_set_dataset_offset(data, c->length, c->xyz[0], c->xyz[1], -c->xyz[2]);
}

static void apply_vectors(struct dataset *data, const struct dataset_change *c)
{
	vis_set_dataset_vectors(data, c->option, c->start, c->length, c->number);
}

static void apply_clip(struct dataset *data, const struct dataset_change *c)
{
	vis_set_dataset_clip(data, &c->clip);
}

static void apply_clear(struct dataset *data, const struct dataset_change *c)
{
	vis_clear_dataset(data);
}

static void apply_reset(struct dataset *data, const struct dataset_change *c)
{
	vis_reset_dataset(data);
}

static void apply_destroy(struct dataset *data, const struct dataset_change *c)
{
	nl_fifo_remove(vis_state.datasets, data);
	vis_free_dataset(data);
}

// A change without a read function has points for its value.
static struct change_type {
	const char *name;
	void (*read)(struct dataset_change *change, VALUE value, const char *name);
	void (*apply)(struct dataset *data, const struct dataset_change *change);
	ID id; // See vis_init_changes
} change_types[] = {
	// The same as in FastGL.state
	{ "points", NULL, apply_points, 0 },
	{ "parent", read_parent, apply_parent, 0 },
	{ "visible", read_visible, apply_visible, 0 },
	{ "position", read_xyz, apply_position, 0 },
	{ "scale", read_xyz, apply_scale, 0 },
	{ "rotation", read_xyz, apply_rotation, 0 },
	{ "pre_rotation", read_xyz, apply_pre_rotation, 0 },
	{ "draw", read_draw, apply_draw, 0 },
	{ "thickness", read_float, apply_thickness, 0 },
	{ "stipple", read_boolean, apply_stipple, 0 },
	{ "color", read_color, apply_color, 0 },
	{ "depth", read_depth, apply_depth, 0 },
	{ "clear_depth", read_boolean, apply_clear_depth, 0 },
	{ "idle_speed", read_float, apply_idle_speed, 0 },
	{ "subset", read_subset, apply_subset, 0 },
	{ "offset", read_offset, apply_offset, 0 },
	{ "vectors", read_vectors, apply_vectors, 0 },
	{ "clip", read_clip, apply_clip, 0 },

	// Actions
	{ "append", NULL, apply_append, 0 },
	{ "append_shift", NULL, apply_append_shift, 0 },
	{ "prepend", NULL, apply_prepend, 0 },
	{ "prepend_shift", NULL, apply_prepend_shift, 0 },
	{ "remove_first", read_count, apply_remove_first, 0 },
	{ "remove_last", read_count, apply_remove_last, 0 },
	{ "move", read_xyz, apply_move, 0 },
	{ "resize", read_xyz, apply_resize, 0 },
	{ "turn", read_xyz, apply_turn, 0 },
	{ "jump", read_jump, apply_jump, 0 },
	{ "home", read_true, apply_home, 0 },
	{ "clear", read_true, apply_clear, 0 },
	{ "reset", read_true, apply_reset, 0 },
	{ "destroy", read_destroy, apply_destroy, 0 },
};

// Looking up names takes longer than everything else here, so do it only once.
static void init_names(struct vis_name *names)
{
	for (; names->name; names++) {
		names->id = rb_intern(names->name);
	}
}

static ID id_method;

void vis_init_changes(void)
{
	init_names(vis_draw_modes);
	init_names(vis_color_modes);
	init_names(vis_depth_funcs);
	init_names(vis_axis_names);
	init_names(transforms);

	for (size_t i = 0; i < ARRAY_SIZE(change_types); i++) {
		change_types[i].id = rb_intern(change_types[i].name);
	}

	id_method = rb_intern("id");
}

static const struct change_type *find_change_type(VALUE key)
{
	if (RB_SYMBOL_P(key)) {
		ID id = SYM2ID(key);
		for (size_t i = 0; i < ARRAY_SIZE(change_types); i++) {
			if (change_types[i].id == id) {
				return &change_types[i];
			}
		}
	}

	rb_raise(rb_eArgError, "Unknown change for a dataset: %+"PRIsVALUE, key);
}

// Runs in the window's thread.
static void apply_changes(const void *item_data, size_t bytes)
{
	const char *next = item_data;
	const char *end = next + bytes;
	struct dataset *data = NULL;

	while (next < end) {
		const struct dataset_change *change = (const struct dataset_change *)next;
		next += change->size;

		// Most changes are for the same dataset as the one before
		if (!data || data->id != change->id) {
			data = change->id == VIS_OVERLAY_ID ? &vis_state.overlay : vis_find_or_create_dataset(change->id);
		}

		if (data) {
			change->apply(data, change);
		}

		if (change->apply == apply_destroy) {
			data = NULL;
		}
	}
}

// Returns the ID from a number, or from an object with an id method.
static int dataset_id(VALUE dataset)
{
	if (!RB_INTEGER_TYPE_P(dataset) && rb_respond_to(dataset, id_method)) {
		dataset = rb_funcallv(dataset, id_method, 0, NULL);
	}

	int id = NUM2INT(dataset);

	if (id == VIS_SCRATCH_ID) {
		rb_raise(rb_eArgError, "Dataset %d is reserved", VIS_SCRATCH_ID);
	}

	return id;
}

struct update_args {
	struct vis_queue_write *w;
	int id;
};

static int append_change(VALUE key, VALUE value, VALUE data)
{
	struct update_args *args = (struct update_args *)data;
	const struct change_type *type = find_change_type(key);

	size_t num_points = 0;
	if (!type->read) {
		value = cast_points(value, &num_points);
	}

	size_t size = sizeof(struct dataset_change) + num_points * sizeof(struct datapoint);
	size = (size + _Alignof(max_align_t) - 1) / _Alignof(max_align_t) * _Alignof(max_align_t);

	// Nothing is sent if there aren't any changes
	if (!args->w->last) {
		push_new_item(args->w, 0)->run = apply_changes;
	}

	struct dataset_change *change = push_extend_item(args->w, size);
	change->size = size;
	change->id = args->id;
	change->apply = type->apply;

	if (type->read) {
		type->read(change, value, type->name);
	} else {
		change->num_points = num_points;
		copy_points(change->points, value, num_points);
	}

	return ST_CONTINUE;
}

static int append_dataset(VALUE dataset, VALUE changes, VALUE data)
{
	struct update_args *args = (struct update_args *)data;

	args->id = dataset_id(dataset);
	Check_Type(changes, T_HASH);
	rb_hash_foreach(changes, append_change, data);

	return ST_CONTINUE;
}

static void append_datasets(struct vis_queue_write *w, VALUE datasets)
{
	struct update_args args = { .w = w };

	rb_hash_foreach(datasets, append_dataset, (VALUE)&args);
}

/*
 * call-seq:
 *   update_datasets(datasets, timeout: nil) -> true or false
 *
 * Sends changes for any number of datasets to the window's thread, which creates
 * the datasets if they don't exist, and makes the changes in order, without
 * drawing between them.  +datasets+ is a Hash from IDs (or MB::Vis::Datasets) to
 * Hashes of changes.  See MB::Vis::Dataset#update for what those can be, and
 * .push for +:timeout+ and the return value.
 *
 * Raises an error without changing anything if there's a mistake in a change.
 */
VALUE ruby_update_datasets(int argc, VALUE *argv, VALUE self)
{
	VALUE datasets, options, timeout = Qundef;

	rb_scan_args(argc, argv, "1:", &datasets, &options);
	if (!NIL_P(options)) {
		static ID timeout_id;
		if (!timeout_id) {
			timeout_id = rb_intern("timeout");
		}
		rb_get_kwargs(options, &timeout_id, 0, 1, &timeout);
	}

	Check_Type(datasets, T_HASH);

	return push_items(append_datasets, datasets, timeout == Qundef ? Qnil : timeout);
}
