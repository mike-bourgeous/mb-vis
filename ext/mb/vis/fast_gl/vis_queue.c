/*
 * A queue of commands and points from Ruby threads to the thread that owns the
 * window.  It replaces the pipe for code in the same process.
 *
 * This works like the audio queue in mb-sound (see FastAudio::Playback): the
 * window's thread never runs Ruby, the queue has a limited size, and writers
 * wait for space without holding the GVL.  A lock is fine here because the
 * window's thread isn't realtime.
 */
#include "vis.h"

// About what fits in the pipe, so programs can't get further ahead of the
// display than they could with the pipe.
#define MAX_QUEUE_BYTES 1048576

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t space; // There's room, or a writer was interrupted (see init_space)
static pthread_cond_t ready = PTHREAD_COND_INITIALIZER; // There's something to read

// All protected by lock
static struct vis_item *head, *tail;
static size_t item_count;
static size_t byte_count;
static int is_open;

// Deadlines shouldn't change if the time of day does.
static void init_space(void)
{
	pthread_condattr_t attr;
	pthread_condattr_init(&attr);
	pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
	pthread_cond_init(&space, &attr);
	pthread_condattr_destroy(&attr);
}

/*
 * Allocates an item with room for the given number of bytes of text (plus a
 * terminating 0) or points.  Returns NULL on error.
 */
struct vis_item *vis_queue_alloc(size_t text_bytes, size_t num_points)
{
	size_t bytes = num_points ? num_points * sizeof(struct datapoint) : text_bytes + 1;
	struct vis_item *item = calloc(1, sizeof(struct vis_item) + bytes);

	if (item) {
		item->bytes = bytes;
		item->num_points = num_points;
	}

	return item;
}

// Adds an item to a write that hasn't been pushed yet.
void vis_queue_append(struct vis_queue_write *w, struct vis_item *item)
{
	if (w->last) {
		w->last->next = item;
	} else {
		w->first = item;
	}
	w->last = item;
	w->count++;
	w->bytes += item->bytes;
}

// Frees an item and all of the items after it.
void vis_queue_free(struct vis_item *first)
{
	while (first) {
		struct vis_item *next = first->next;
		free(first);
		first = next;
	}
}

void vis_queue_open(void)
{
	static pthread_once_t once = PTHREAD_ONCE_INIT;
	pthread_once(&once, init_space);

	pthread_mutex_lock(&lock);
	is_open = 1;
	pthread_mutex_unlock(&lock);
}

// Discards anything left in the queue, and makes waiting writers give up.
void vis_queue_close(void)
{
	pthread_mutex_lock(&lock);

	is_open = 0;

	vis_queue_free(head);
	head = NULL;
	tail = NULL;
	item_count = 0;
	byte_count = 0;

	pthread_cond_broadcast(&space);
	pthread_mutex_unlock(&lock);
}

/*
 * Adds w's items to the queue with nothing from other threads between them,
 * first waiting for space.  Sets w->result.  The queue owns the items if the
 * result is VIS_QUEUE_ADDED; otherwise none of them were added.
 */
void vis_queue_push(struct vis_queue_write *w)
{
	pthread_mutex_lock(&lock);

	// Writes larger than the whole queue have to fit when it's empty
	int timed_out = 0;
	while (is_open && !w->interrupted && !w->nowait && !timed_out &&
			byte_count > 0 && byte_count + w->bytes > MAX_QUEUE_BYTES) {
		if (w->deadline) {
			timed_out = pthread_cond_timedwait(&space, &lock, w->deadline) == ETIMEDOUT;
		} else {
			pthread_cond_wait(&space, &lock);
		}
	}

	if (!is_open) {
		w->result = VIS_QUEUE_CLOSED;
	} else if (w->interrupted) {
		w->result = VIS_QUEUE_INTERRUPTED;
	} else if (timed_out) {
		w->result = VIS_QUEUE_FULL;
	} else {
		if (tail) {
			tail->next = w->first;
		} else {
			head = w->first;
		}
		tail = w->last;
		item_count += w->count;
		byte_count += w->bytes;
		w->result = VIS_QUEUE_ADDED;

		pthread_cond_signal(&ready);
	}

	pthread_mutex_unlock(&lock);
}

// Makes vis_queue_push return, if it's waiting for space.
void vis_queue_interrupt(struct vis_queue_write *w)
{
	pthread_mutex_lock(&lock);
	w->interrupted = 1;
	pthread_cond_broadcast(&space);
	pthread_mutex_unlock(&lock);
}

// Returns the next item, which the caller must free, or NULL if there isn't one.
struct vis_item *vis_queue_take(void)
{
	pthread_mutex_lock(&lock);

	struct vis_item *item = head;
	if (item) {
		head = item->next;
		if (!head) {
			tail = NULL;
		}
		item_count--;
		byte_count -= item->bytes;

		pthread_cond_broadcast(&space);
	}

	pthread_mutex_unlock(&lock);

	return item;
}

size_t vis_queue_count(void)
{
	pthread_mutex_lock(&lock);
	size_t count = item_count;
	pthread_mutex_unlock(&lock);

	return count;
}

// Waits up to a millisecond for something to read.
void vis_queue_wait(void)
{
	struct timespec end;
	clock_gettime(CLOCK_REALTIME, &end);
	end.tv_nsec += 1000000;
	if (end.tv_nsec >= 1000000000) {
		end.tv_sec++;
		end.tv_nsec -= 1000000000;
	}

	pthread_mutex_lock(&lock);
	if (!head) {
		pthread_cond_timedwait(&ready, &lock, &end);
	}
	pthread_mutex_unlock(&lock);
}
