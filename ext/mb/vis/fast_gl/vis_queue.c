/*
 * A queue of commands and points from Ruby threads to the thread that owns the
 * window. 
 *
 * This works like the audio queue in mb-sound (see FastAudio::Playback): the
 * window's thread never runs Ruby, the queue has a limited size, and writers
 * wait for space without holding the GVL.  A lock is fine here because the
 * window's thread isn't realtime.
 */
#include "vis.h"

// Keeps programs from getting too far ahead of the display.
#define MAX_QUEUE_BYTES 1048576

static pthread_mutex_t lock; // Only held briefly, never while drawing; see lock_queue
static pthread_cond_t space; // There's room, or a writer was interrupted
static pthread_cond_t ready = PTHREAD_COND_INITIALIZER; // There's something to read

// All protected by lock
static struct vis_item *head, *tail;
static size_t item_count;
static size_t byte_count;
static int is_open;

static void init_locks(void)
{
	// Realtime threads can push (e.g. audio), so raise the priority of a thread
	// that has the lock while they wait for it.
	pthread_mutexattr_t mutex_attr;
	pthread_mutexattr_init(&mutex_attr);
	pthread_mutexattr_setprotocol(&mutex_attr, PTHREAD_PRIO_INHERIT);
	pthread_mutex_init(&lock, &mutex_attr);
	pthread_mutexattr_destroy(&mutex_attr);

	// Deadlines shouldn't change if the time of day does.
	pthread_condattr_t cond_attr;
	pthread_condattr_init(&cond_attr);
	pthread_condattr_setclock(&cond_attr, CLOCK_MONOTONIC);
	pthread_cond_init(&space, &cond_attr);
	pthread_condattr_destroy(&cond_attr);
}

static void lock_queue(void)
{
	static pthread_once_t once = PTHREAD_ONCE_INIT;
	pthread_once(&once, init_locks);
	pthread_mutex_lock(&lock);
}

/*
 * Allocates an item with room for the given number of zeroed bytes, or of points
 * if that isn't 0.  Returns NULL on error.
 */
struct vis_item *vis_queue_alloc(size_t bytes, size_t num_points)
{
	if (num_points) {
		bytes = num_points * sizeof(struct datapoint);
	}

	struct vis_item *item = calloc(1, sizeof(struct vis_item) + bytes);

	if (item) {
		item->bytes = bytes;
		item->capacity = bytes;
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

// Changes the space for data in a write's only item.  Returns the item, which may
// have moved, or NULL if there isn't enough memory (then the old one stays).
struct vis_item *vis_queue_resize(struct vis_queue_write *w, size_t capacity)
{
	struct vis_item *item = realloc(w->first, sizeof(struct vis_item) + capacity);

	if (item) {
		item->capacity = capacity;
		w->first = item;
		w->last = item;
	}

	return item;
}

// Frees an item and all of the items after it.
void vis_queue_free(struct vis_item *first)
{
	while (first) {
		struct vis_item *next = first->next;
		if (first->request) {
			vis_cancel_state_request(first->request);
		}
		free(first);
		first = next;
	}
}

void vis_queue_open(void)
{
	lock_queue();
	is_open = 1;
	pthread_mutex_unlock(&lock);
}

// Discards anything left in the queue, and makes waiting writers give up.
void vis_queue_close(void)
{
	lock_queue();

	is_open = 0;

	struct vis_item *unused = head;
	head = NULL;
	tail = NULL;
	item_count = 0;
	byte_count = 0;

	pthread_cond_broadcast(&space);
	pthread_mutex_unlock(&lock);

	vis_queue_free(unused);
}

/*
 * Adds w's items to the queue with nothing from other threads between them,
 * first waiting for space.  Sets w->result.  The queue owns the items if the
 * result is VIS_QUEUE_ADDED; otherwise none of them were added.
 */
void vis_queue_push(struct vis_queue_write *w)
{
	lock_queue();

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
	lock_queue();
	w->interrupted = 1;
	pthread_cond_broadcast(&space);
	pthread_mutex_unlock(&lock);
}

// Returns the next item, which the caller must free, or NULL if there isn't one.
struct vis_item *vis_queue_take(void)
{
	lock_queue();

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
	lock_queue();
	size_t count = item_count;
	pthread_mutex_unlock(&lock);

	return count;
}

// Waits up to a millisecond for something to read.  Returns nonzero if there is
// something.
int vis_queue_wait(void)
{
	struct timespec end;
	clock_gettime(CLOCK_REALTIME, &end);
	end.tv_nsec += 1000000;
	if (end.tv_nsec >= 1000000000) {
		end.tv_sec++;
		end.tv_nsec -= 1000000000;
	}

	lock_queue();
	if (!head) {
		pthread_cond_timedwait(&ready, &lock, &end);
	}
	int is_ready = head != NULL;
	pthread_mutex_unlock(&lock);

	return is_ready;
}
