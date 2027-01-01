/*
 * Sends commands and points from Ruby threads to the window's thread.
 */
#include "vis.h"

#include <numo/narray.h>
#include <ruby/thread.h>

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

		struct vis_item *item = vis_queue_alloc(length + 1, 0);
		append_item(w, item);
		memcpy(item->data, line, length);
		item->data[length] = '\n';

		line += length + 1;
	}

	RB_GC_GUARD(command);
}

// Adds a copy of an NArray of points to a write.
static void append_points(struct vis_queue_write *w, VALUE points)
{
	points = rb_funcall(numo_cSFloat, rb_intern("cast"), 1, points);

	if (RNARRAY_NDIM(points) != 2 || RNARRAY_SHAPE(points)[1] != 8) {
		rb_raise(rb_eArgError, "Points must have 2 dimensions, with 8 columns (x, y, z, r, g, b, a, disconnect)");
	}

	size_t count = RNARRAY_SHAPE(points)[0];
	if (count == 0) {
		return;
	}

	if (!RTEST(nary_check_contiguous(points))) {
		points = nary_dup(points);
	}

	const float *in = (const float *)(nary_get_pointer_for_read(points) + nary_get_offset(points));

	struct vis_item *item = vis_queue_alloc(0, count);
	append_item(w, item);

	struct datapoint *out = (struct datapoint *)item->data;
	for (size_t i = 0; i < count; i++, in += 8) {
		out[i] = (struct datapoint){
			.x = in[0], .y = in[1], .z = in[2],
			.r = in[3], .g = in[4], .b = in[5], .a = in[6],
			.disconnect = in[7] != 0,
		};
	}

	RB_GC_GUARD(points);
}

struct push_args {
	struct vis_queue_write w;
	struct timespec deadline;
	int keep_gvl; // For pushes that don't wait, since getting the GVL back can take a while
	VALUE items;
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

	for (long i = 0; i < RARRAY_LEN(args->items); i++) {
		VALUE item = RARRAY_AREF(args->items, i);

		if (RB_TYPE_P(item, T_STRING)) {
			append_commands(w, item);
		} else {
			append_points(w, item);
		}
	}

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
	struct push_args args = { 0 };
	VALUE options, timeout = Qundef;

	rb_scan_args(argc, argv, "*:", &args.items, &options);
	if (!NIL_P(options)) {
		rb_get_kwargs(options, (ID[]){ rb_intern("timeout") }, 0, 1, &timeout);
	}

	if (timeout != Qundef && !NIL_P(timeout)) {
		args.keep_gvl = set_deadline(&args.deadline, timeout);
		args.w.deadline = &args.deadline;
	}

	return rb_ensure(push_body, (VALUE)&args, push_ensure, (VALUE)&args);
}

/*
 * Returns the number of commands and groups of points from push that the
 * window's thread hasn't started on yet.
 */
VALUE ruby_pending(__attribute__((__unused__)) VALUE self)
{
	return SIZET2NUM(vis_queue_count());
}
