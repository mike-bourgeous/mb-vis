/*
 * FastGL.update_dataset: changes datasets using Ruby values instead of text.
 *
 * Ruby's thread checks and converts each change, and the window's thread applies
 * it later.
 */
#include "vis.h"

// Names ///////////////////////////////////////////////////////////////////////
// These are also used for FastGL.state.

const struct vis_name vis_draw_modes[] = {
	{ "default", DRAW_DEFAULT },
	{ "points", DRAW_POINTS },
	{ "lines", DRAW_LINES },
	{ "triangles", DRAW_TRIANGLES },
	{ "triangle_fan", DRAW_FAN },
	{ "quads", DRAW_QUADS },
	{ NULL }
};

const struct vis_name vis_color_modes[] = {
	{ "normal", COLOR_NORMAL },
	{ "hue", COLOR_HUE },
	{ "fade", COLOR_FADE },
	{ "hue_fade", COLOR_HUE_FADE },
	{ "alpha", COLOR_ALPHA },
	{ NULL }
};

const struct vis_name vis_depth_funcs[] = {
	{ "always", GL_ALWAYS },
	{ "never", GL_NEVER },
	{ "greater", GL_GREATER },
	{ "gequal", GL_GEQUAL },
	{ "equal", GL_EQUAL },
	{ "notequal", GL_NOTEQUAL },
	{ "lequal", GL_LEQUAL },
	{ "less", GL_LESS },
	{ NULL }
};

const struct vis_name vis_axis_names[] = {
	{ "x", VECTOR_X_AXIS },
	{ "y", VECTOR_Y_AXIS },
	{ "z", VECTOR_Z_AXIS },
	{ NULL }
};

// Values for :jump
static const struct vis_name transforms[] = {
	{ "visible", JUMP_VISIBLE },
	{ "position", JUMP_POSITION },
	{ "scale", JUMP_SCALE },
	{ "rotation", JUMP_ROTATION },
	{ "pre_rotation", JUMP_PRE_ROTATION },
	{ NULL }
};

// Returns a Symbol, or nil if the value isn't in the list.
VALUE vis_name_symbol(const struct vis_name *names, int value)
{
	for (; names->name; names++) {
		if (names->value == value) {
			return ID2SYM(rb_intern(names->name));
		}
	}

	return Qnil;
}

// Returns the value for a Symbol, or raises an error.
static int name_value(const struct vis_name *names, VALUE symbol, const char *what)
{
	VALUE list = rb_str_new_cstr("");

	for (const struct vis_name *n = names; n->name; n++) {
		if (RB_SYMBOL_P(symbol) && SYM2ID(symbol) == rb_intern(n->name)) {
			return n->value;
		}
		rb_str_catf(list, "%s:%s", n == names ? "" : ", ", n->name);
	}

	rb_raise(rb_eArgError, "Unknown %s %+"PRIsVALUE" (use %"PRIsVALUE")", what, symbol, list);
}

// Changes /////////////////////////////////////////////////////////////////////

// A change to a dataset, as the data of a queue item.  Each type of change only
// uses some of these.
struct dataset_change {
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

	c->option = NUM2INT(value);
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
static const struct change_type {
	const char *name;
	void (*read)(struct dataset_change *change, VALUE value, const char *name);
	void (*apply)(struct dataset *data, const struct dataset_change *change);
} change_types[] = {
	// The same as in FastGL.state
	{ "points", NULL, apply_points },
	{ "parent", read_parent, apply_parent },
	{ "visible", read_visible, apply_visible },
	{ "position", read_xyz, apply_position },
	{ "scale", read_xyz, apply_scale },
	{ "rotation", read_xyz, apply_rotation },
	{ "pre_rotation", read_xyz, apply_pre_rotation },
	{ "draw", read_draw, apply_draw },
	{ "thickness", read_float, apply_thickness },
	{ "stipple", read_boolean, apply_stipple },
	{ "color", read_color, apply_color },
	{ "depth", read_depth, apply_depth },
	{ "clear_depth", read_boolean, apply_clear_depth },
	{ "idle_speed", read_float, apply_idle_speed },
	{ "subset", read_subset, apply_subset },
	{ "offset", read_offset, apply_offset },
	{ "vectors", read_vectors, apply_vectors },
	{ "clip", read_clip, apply_clip },

	// Actions
	{ "append", NULL, apply_append },
	{ "append_shift", NULL, apply_append_shift },
	{ "prepend", NULL, apply_prepend },
	{ "prepend_shift", NULL, apply_prepend_shift },
	{ "remove_first", read_count, apply_remove_first },
	{ "remove_last", read_count, apply_remove_last },
	{ "move", read_xyz, apply_move },
	{ "resize", read_xyz, apply_resize },
	{ "turn", read_xyz, apply_turn },
	{ "jump", read_jump, apply_jump },
	{ "home", read_true, apply_home },
	{ "clear", read_true, apply_clear },
	{ "reset", read_true, apply_reset },
	{ "destroy", read_destroy, apply_destroy },
};

static const struct change_type *find_change_type(VALUE key)
{
	for (size_t i = 0; i < ARRAY_SIZE(change_types); i++) {
		if (RB_SYMBOL_P(key) && SYM2ID(key) == rb_intern(change_types[i].name)) {
			return &change_types[i];
		}
	}

	rb_raise(rb_eArgError, "Unknown change for a dataset: %+"PRIsVALUE, key);
}

// Runs in the window's thread.
static void apply_change(const void *item_data)
{
	const struct dataset_change *change = item_data;
	struct dataset *data = change->id == VIS_OVERLAY_ID ? &vis_state.overlay : vis_find_or_create_dataset(change->id);

	if (data) {
		change->apply(data, change);
	}
}

struct update_args {
	int id;
	struct vis_queue_write *w;
};

static int append_change(VALUE key, VALUE value, VALUE data)
{
	struct update_args *args = (struct update_args *)data;
	const struct change_type *type = find_change_type(key);

	size_t num_points = 0;
	if (!type->read) {
		value = cast_points(value, &num_points);
	}

	struct vis_item *item = push_new_item(args->w, sizeof(struct dataset_change) + num_points * sizeof(struct datapoint));
	item->run = apply_change;

	struct dataset_change *change = (struct dataset_change *)item->data;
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

static void append_changes(struct vis_queue_write *w, VALUE data)
{
	struct update_args args = { .id = NUM2INT(RARRAY_AREF(data, 0)), .w = w };
	rb_hash_foreach(RARRAY_AREF(data, 1), append_change, (VALUE)&args);
}

/*
 * call-seq:
 *   update_dataset(id, changes, timeout: nil) -> true or false
 *
 * Sends a Hash of changes for a dataset to the window's thread, which creates
 * the dataset if it doesn't exist, and makes the changes in order, without
 * drawing between them.  See MB::Vis::Dataset#update for what they can be, and
 * .push for +:timeout+ and the return value.
 *
 * Raises an error without changing anything if there's a mistake in a change.
 */
VALUE ruby_update_dataset(int argc, VALUE *argv, VALUE self)
{
	VALUE id, changes, options, timeout = Qundef;

	rb_scan_args(argc, argv, "2:", &id, &changes, &options);
	if (!NIL_P(options)) {
		rb_get_kwargs(options, (ID[]){ rb_intern("timeout") }, 0, 1, &timeout);
	}

	if (NUM2INT(id) == VIS_SCRATCH_ID) {
		rb_raise(rb_eArgError, "Dataset %d is reserved", VIS_SCRATCH_ID);
	}
	Check_Type(changes, T_HASH);

	return push_items(append_changes, rb_ary_new_from_args(2, id, changes), timeout == Qundef ? Qnil : timeout);
}
