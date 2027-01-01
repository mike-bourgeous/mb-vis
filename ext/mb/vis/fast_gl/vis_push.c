/*
 * Sends commands and points from Ruby threads to the window's thread.
 */
#include "vis.h"

#include <numo/narray.h>
#include <ruby/thread.h>

#define MAX_SPARE_BYTES 1048576

static void *push_item(void *data)
{
	vis_queue_push(data);
	return NULL;
}

static void interrupt_push(void *data)
{
	vis_queue_interrupt(data);
}

static void append_item(struct vis_queue_write *w, struct vis_item *item)
{
	if (!item) {
		rb_memerror();
	}

	vis_queue_append(w, item);
}

// Adds a command, or several separated by newlines, to a write.
static void append_commands(struct vis_queue_write *w, VALUE command)
{
	const char *line = RSTRING_PTR(command);
	const char *end = line + RSTRING_LEN(command);

	if (memchr(line, 0, end - line)) {
		rb_raise(rb_eArgError, "Commands can't contain null bytes");
	}

	while (line < end) {
		const char *newline = memchr(line, '\n', end - line);
		size_t length = (newline ? newline : end) - line;

		if (length >= 7 && !memcmp(line, "BINDATA", 7)) {
			rb_raise(rb_eArgError, "Use an array of points instead of BINDATA");
		}

		struct vis_item *item = vis_queue_alloc(length + 2, 0); // Newline and terminating 0
		append_item(w, item);
		memcpy(item->data, line, length);
		item->data[length] = '\n';

		line += length + 1;
	}

	RB_GC_GUARD(command);
}

// Adds an item with the given number of zeroed bytes to a write, or raises an error.
struct vis_item *push_new_item(struct vis_queue_write *w, size_t bytes)
{
	struct vis_item *item = vis_queue_alloc(bytes, 0);
	append_item(w, item);
	return item;
}

// Adds zeroed space to the end of a write's only item, and returns it.  This is
// only valid until the next call.  Raises an error if there isn't enough memory.
void *push_extend_item(struct vis_queue_write *w, size_t bytes)
{
	if (w->count != 1) {
		rb_raise(rb_eRuntimeError, "BUG: can only extend a single item, not %zu", (size_t)w->count);
	}

	struct vis_item *item = w->last;
	size_t needed = item->bytes + bytes;

	if (needed > item->capacity) {
		// Leave room for more small changes, but don't double a large array
		size_t capacity = needed + MIN_NUM(needed, MAX_SPARE_BYTES);
		if (!(item = vis_queue_resize(w, capacity))) {
			rb_memerror();
		}
	}

	void *space = item->data + item->bytes;
	memset(space, 0, bytes);
	item->bytes = needed;
	w->bytes += bytes;

	return space;
}

/*
 * Returns an NArray for copy_points, and sets count to its number of points.
 * Raises an error if it has the wrong shape.
 */
VALUE cast_points(VALUE points, size_t *count)
{
	if (CLASS_OF(points) != numo_cSFloat) {
		points = rb_funcall(numo_cSFloat, rb_intern("cast"), 1, points);
	}

	if (RNARRAY_NDIM(points) != 2 || RNARRAY_SHAPE(points)[1] != 8) {
		rb_raise(rb_eArgError, "Points must have 2 dimensions, with 8 columns (x, y, z, r, g, b, a, disconnect)");
	}

	*count = RNARRAY_SHAPE(points)[0];
	if (*count > 0 && !RTEST(nary_check_contiguous(points))) {
		points = nary_dup(points);
	}

	return points;
}

// Copies points from a result of cast_points.
void copy_points(struct datapoint *out, VALUE points, size_t count)
{
	if (count == 0) {
		return;
	}

	const float *in = (const float *)(nary_get_pointer_for_read(points) + nary_get_offset(points));

	for (size_t i = 0; i < count; i++, in += 8) {
		out[i] = (struct datapoint){
			.x = in[0], .y = in[1], .z = in[2],
			.r = in[3], .g = in[4], .b = in[5], .a = in[6],
			.disconnect = in[7] != 0,
		};
	}

	RB_GC_GUARD(points);
}

// Adds a copy of an NArray of points to a write.
static void append_points(struct vis_queue_write *w, VALUE points)
{
	size_t count;
	points = cast_points(points, &count);
	if (count == 0) {
		return;
	}

	struct vis_item *item = vis_queue_alloc(0, count);
	append_item(w, item);
	copy_points((struct datapoint *)item->data, points, count);
}

struct push_args {
	struct vis_queue_write w;
	struct timespec deadline;
	int keep_gvl; // For pushes that don't wait, since getting the GVL back can take a while
	void (*append)(struct vis_queue_write *w, VALUE data);
	VALUE data;
};

/*
 * Adds items to the queue, waiting for space without the GVL unless keep_gvl is
 * set.  Raises an error if the visualization isn't running.
 */
void push_write(struct vis_queue_write *w, int keep_gvl)
{
	if (keep_gvl) {
		vis_queue_push(w);
	}

	while (w->result == VIS_QUEUE_INTERRUPTED) {
		w->interrupted = 0;
		rb_thread_call_without_gvl(push_item, w, interrupt_push, w);
	}

	if (w->result == VIS_QUEUE_CLOSED) {
		rb_raise(rb_eRuntimeError, "Visualization was not started");
	}
}

static VALUE push_body(VALUE data)
{
	struct push_args *args = (struct push_args *)data;
	struct vis_queue_write *w = &args->w;

	args->append(w, args->data);
	if (w->count == 0) {
		return Qtrue;
	}

	// Waiting for space in the window's own thread would never end
	w->nowait = gl_win.opened && pthread_equal(gl_win.owner, pthread_self());

	push_write(w, args->keep_gvl);

	return w->result == VIS_QUEUE_ADDED ? Qtrue : Qfalse;
}

// Frees the items if an error or a full queue kept them from being added.
static VALUE push_ensure(VALUE data)
{
	struct push_args *args = (struct push_args *)data;

	if (args->w.result != VIS_QUEUE_ADDED) {
		vis_queue_free(args->w.first);
	}

	return Qnil;
}

/*
 * Sets deadline to the given number of seconds from now.  Returns nonzero if
 * that's right away.
 */
int set_deadline(struct timespec *deadline, VALUE timeout)
{
	struct timeval wait = rb_time_interval(timeout); // raises an error if negative

	clock_gettime(CLOCK_MONOTONIC, deadline);
	deadline->tv_sec += wait.tv_sec;
	deadline->tv_nsec += wait.tv_usec * 1000;
	if (deadline->tv_nsec >= 1000000000) {
		deadline->tv_sec++;
		deadline->tv_nsec -= 1000000000;
	}

	return wait.tv_sec == 0 && wait.tv_usec == 0;
}

/*
 * Calls append to add items to a write, then adds them all to the queue, waiting
 * up to timeout (nil for no limit) for space.  Returns true, or false if there
 * wasn't enough space in time.
 */
VALUE push_items(void (*append)(struct vis_queue_write *w, VALUE data), VALUE data, VALUE timeout)
{
	struct push_args args = { .append = append, .data = data };

	if (!NIL_P(timeout)) {
		args.keep_gvl = set_deadline(&args.deadline, timeout);
		args.w.deadline = &args.deadline;
	}

	VALUE added = rb_ensure(push_body, (VALUE)&args, push_ensure, (VALUE)&args);
	RB_GC_GUARD(data);

	return added;
}

static void append_commands_and_points(struct vis_queue_write *w, VALUE items)
{
	for (long i = 0; i < RARRAY_LEN(items); i++) {
		VALUE item = RARRAY_AREF(items, i);

		if (RB_TYPE_P(item, T_STRING)) {
			append_commands(w, item);
		} else {
			append_points(w, item);
		}
	}
}

/*
 * call-seq:
 *   push(*items, timeout: nil) -> true or false
 *
 * Sends commands and points to the window's thread, which handles them later,
 * in order.  Any thread can call this.  The items are added together, so items
 * from other threads can't end up between them.
 *
 * Strings are visualization commands, separated by newlines.  These are the
 * ones listed in vis.c, except for BINDATA.  Mistakes in commands are only printed.
 *
 * Other items are points for the scratch dataset (the DATASET n PUSH command
 * shows them).  They must be a Numo::NArray, or something Numo::SFloat.cast
 * accepts, with a row for each point, and columns for x, y, z, red, green,
 * blue, alpha, and disconnect (nonzero to start a new line).  They are copied,
 * so the array can be reused right away.
 *
 * Waits for space (without the GVL) if too much is waiting to be drawn.  If
 * +:timeout+ is given, returns false without adding anything after waiting for
 * that many seconds.  Use 0 for threads that must not wait, like audio.
 *
 * Example:
 *     FastGL.push('CLEAR', points, 'DATASET 1 PUSH')
 */
VALUE ruby_push(int argc, VALUE *argv, __attribute__((__unused__)) VALUE self)
{
	VALUE items, options, timeout = Qundef;

	rb_scan_args(argc, argv, "*:", &items, &options);
	if (!NIL_P(options)) {
		rb_get_kwargs(options, (ID[]){ rb_intern("timeout") }, 0, 1, &timeout);
	}

	return push_items(append_commands_and_points, items, timeout == Qundef ? Qnil : timeout);
}

/*
 * Returns the number of commands and groups of points from push that the
 * window's thread hasn't started on yet.
 */
VALUE ruby_pending(__attribute__((__unused__)) VALUE self)
{
	return SIZET2NUM(vis_queue_count());
}
