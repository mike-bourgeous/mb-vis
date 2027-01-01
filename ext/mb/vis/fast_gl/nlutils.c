/*
 * The few parts of nlutils (https://github.com/nitrogenlogic/nlutils) used by
 * the visualization code.
 *
 * Copyright (C)2009-2022 Mike Bourgeous.  nlutils is released under the AGPLv3;
 * its author released these parts under this project's license (see LICENSE).
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fast_gl.h"
#include "nlutils.h"

/*
 * Single fifo element.
 */
struct nl_fifo_element {
	struct nl_fifo_element *next;
	void *data;
	struct nl_fifo *l;
};

/*
 * Error indicator used by nl_fifo_next
 */
static const struct nl_fifo_element fe;
const struct nl_fifo_element * const nl_fifo_error = &fe;

/*
 * Creates a new empty fifo.
 */
struct nl_fifo *nl_fifo_create(void)
{
	struct nl_fifo *l;

	l = calloc(1, sizeof(struct nl_fifo));
	if(l == NULL) {
		ERRNO_OUT("Error allocating new fifo");
		return NULL;
	}

	return l;
}

/*
 * Removes all elements from and destroys an existing fifo.  A NULL fifo is
 * ignored.
 */
void nl_fifo_destroy(struct nl_fifo *l)
{
	struct nl_fifo_element *cur, *next;

	if(l != NULL) {
		// Call nl_fifo_clear() here?  It would be slightly slower by a
		// couple of instructions, but would reduce code size
		cur = l->first;
		while(cur != NULL) {
			next = cur->next;
			free(cur);
			cur = next;
		}
		free(l);
	}
}

/*
 * Checks for NULL parameters and allocates a new element.  Returns NULL if
 * either NULL checks or allocation failed.  For use by nl_fifo_put() and
 * nl_fifo_prepend().
 */
static struct nl_fifo_element *nl_fifo_allocate_new_element(struct nl_fifo *l, void *data)
{
	struct nl_fifo_element *e;

	if(CHECK_NULL(l) || CHECK_NULL(data)) {
		return NULL;
	}

	e = malloc(sizeof(struct nl_fifo_element));
	if(e == NULL) {
		ERRNO_OUT("Error allocating new fifo element");
		return NULL;
	}
	e->data = data;
	e->next = NULL;
	e->l = l;

	return e;
}

/*
 * Adds a new element to the end of the fifo.  The return value is the number
 * of elements in the fifo after the new element is added, or negative on
 * error.  NULL data is considered to be an error.
 */
int nl_fifo_put(struct nl_fifo *l, void *data)
{
	struct nl_fifo_element *e = nl_fifo_allocate_new_element(l, data);
	if (e == NULL) {
		return -1;
	}

	// If it ever comes down to it, there's probably a slightly faster way
	// to organize the list, to avoid these conditionals.
	if(l->count == 0) {
		l->first = e;
		l->last = e;
	} else {
		l->last->next = e;
		l->last = e;
	}

	l->count++;

	return l->count;
}

/*
 * Removes the least-recently-added element from the fifo.  Returns NULL if the
 * list is empty or an error occurs.
 */
void *nl_fifo_get(struct nl_fifo *l)
{
	struct nl_fifo_element *e;
	void *data;

	if(CHECK_NULL(l)) {
		return NULL;
	}
	if(l->count == 0) {
		return NULL;
	}

	e = l->first;
	data = e->data;
	l->first = e->next;
	free(e);

	if (l->first == NULL) {
		l->last = NULL;
	}
	
	l->count--;

	return data;
}

/*
 * Removes the least-recently-added instance of the given element from the
 * fifo.  Returns 0 if the element existed and was deleted, -1 if the element
 * did not exist or an error occurred.
 */
int nl_fifo_remove(struct nl_fifo *l, void *data)
{
	struct nl_fifo_element *cur, *prev;

	if(CHECK_NULL(l) || CHECK_NULL(data)) {
		return -1;
	}

	if(l->count == 0) {
		ERROR_OUT("Cannot remove an element from an empty FIFO; this is probably a bug.\n");
		return -1;
	}

	prev = NULL;
	cur = l->first;
	while(cur != NULL) {
		if(cur->data == data) {
			if(prev != NULL) {
				prev->next = cur->next;
			} else {
				l->first = cur->next;
			}
			if(l->last == cur) {
				l->last = prev;
			}
			l->count--;
			free(cur);

			return 0;
		}
		prev = cur;
		cur = cur->next;
	}

	return -1;
}

/*
 * Iterates through FIFO elements without altering the list.  For the first
 * call, *iter should be NULL.  For subsequent calls, *iter should be
 * unmodified.  The FIFO should be modifiable in the following ways while
 * iterating:
 *
 *  - Removing any element before the current element
 *  - Removing any element after the current element
 *  - Adding an element to the end of the list (the new element will not be
 *  iterated if the last-returned element was the last element in the list)
 *
 * To avoid use-after-free bugs, remove the current element by storing it in a
 * *prev pointer while iterating, then removing it on the next iteration.  In
 * general, list modification during iteration should be avoided as it is
 * poorly tested.
 *
 * The behavior is undefined if nl_fifo_next() is called again with the same
 * parameters after the list end is reached.
 *
 * Returns NULL at list end.  Returns NULL and stores nl_fifo_error in *iter on
 * error (unless iter is NULL).
 */
void *nl_fifo_next(struct nl_fifo *l, const struct nl_fifo_element **iter)
{
	if(CHECK_NULL(l) || CHECK_NULL(iter)) {
		if(iter != NULL) {
			*iter = nl_fifo_error;
		}
		return NULL;
	}

	if(*iter == nl_fifo_error) {
		ERROR_OUT("Iterator is the error indicator, nl_fifo_error!\n");
		ERROR_OUT("nl_fifo_next() was called again after an error occurred.\n");
		*iter = nl_fifo_error;
		return NULL;
	}

	if(*iter != NULL && (*iter)->l != l) {
		ERROR_OUT("Iterator is from a different list!\n");
		*iter = nl_fifo_error;
		return NULL;
	}

	if(l->count == 0) {
		return NULL;
	}

	if(*iter == NULL) {
		*iter = l->first;
	} else {
		*iter = (*iter)->next;
	}

	return *iter == NULL ? NULL : (*iter)->data;
}

/*
 * Removes all elements from the FIFO, calling the given callback (if not NULL)
 * for each element before its removal.  The callback may be used e.g. to free
 * memory pointed to by each element.
 *
 * This is not a thread-safe operation.
 */
void nl_fifo_clear_cb(struct nl_fifo *l, void (*cb)(void *el, void *user_data), void *user_data)
{
	if (CHECK_NULL(l)) {
		return;
	}

	nl_fifo_remove_start(l, l->count, cb, user_data);
}

/*
 * Removes the first count elements from the FIFO, calling the given callback
 * (if not NULL) for each element before its removal.  Returns the number of
 * elements remaining after removal, or 0 if the fifo was NULL.
 *
 * This is not a thread-safe operation.
 */
unsigned int nl_fifo_remove_start(struct nl_fifo *l, unsigned int count, void (*cb)(void *el, void *user_data), void *user_data)
{
	if (CHECK_NULL(l)) {
		return 0;
	}

	struct nl_fifo_element *cur = l->first;
	struct nl_fifo_element *next;
	unsigned int i = 0;

	for (i = 0; i < count && cur != NULL; i++) {
		next = cur->next;
		if(cb != NULL) {
			cb(cur->data, user_data);
		}
		free(cur);
		cur = next;
		l->count -= 1;
	}

	l->first = cur;

	if (cur == NULL) {
		l->last = NULL;
	}

	return l->count;
}

/*
 * Removes the last count elements from the FIFO, calling the given callback
 * (if not NULL) for each element before its removal.  Returns the number of
 * elements remaining after removal, or 0 if the fifo was NULL.
 *
 * This is not a thread-safe operation.
 */
unsigned int nl_fifo_remove_end(struct nl_fifo *l, unsigned int count, void (*cb)(void *el, void *user_data), void *user_data)
{
	if (CHECK_NULL(l)) {
		return 0;
	}

	if (count >= l->count) {
		// Remove everything
		nl_fifo_clear_cb(l, cb, user_data);
		return 0;
	}

	unsigned int start_offset = l->count - count;

	struct nl_fifo_element *cur = l->first;
	struct nl_fifo_element *prev = NULL;
	struct nl_fifo_element *next = NULL;
	unsigned int i = 0;
	for (i = 0; i < start_offset; i++) {
		prev = cur;
		cur = cur->next;
	}

	// Because of the count comparison above, prev should never be null
	if (CHECK_NULL(prev)) {
		ERROR_OUT("BUG: previous pointer is NULL after iterating to start_offset\n");
		abort();
	}

	for (i = 0; i < count && cur != NULL; i++) {
		next = cur->next;
		if(cb != NULL) {
			cb(cur->data, user_data);
		}
		free(cur);
		cur = next;
		l->count -= 1;
	}

	l->last = prev;
	prev->next = NULL;

	return l->count;
}

/*
 * Removes all elements from src and prepends them to the beginning of dest.
 * Afterward, nl_fifo_get(dest) would return all the elements from src first,
 * then all the elements from dest.  Returns the resulting number of elements
 * in dest.
 */
unsigned int nl_fifo_concat_start(struct nl_fifo *src, struct nl_fifo *dest)
{
	if (CHECK_NULL(src) || CHECK_NULL(dest)) {
		return dest ? dest->count : 0;
	}

	struct nl_fifo_element *src_first = src->first;
	struct nl_fifo_element *src_last = src->last;

	src->first = NULL;
	src->last = NULL;

	struct nl_fifo_element *cur = src_first;
	while (cur != NULL) {
		cur->l = dest;
		cur = cur->next;
	}

	if (src->count > 0) {
		src_last->next = dest->first;
		dest->first = src_first;

		if (dest->count == 0) {
			dest->last = src_last;
		}
	}

	dest->count += src->count;
	src->count = 0;

	return dest->count;
}

/*
 * Removes all elements from src and concatenates them to the end of dest.
 * Afterward, nl_fifo_get(dest) would return all the elements from dest first,
 * then all the elements from src.  Returns the resulting number of elements in
 * dest.
 */
unsigned int nl_fifo_concat_end(struct nl_fifo *src, struct nl_fifo *dest)
{
	if (CHECK_NULL(src) || CHECK_NULL(dest)) {
		return dest ? dest->count : 0;
	}

	struct nl_fifo_element *src_first = src->first;
	struct nl_fifo_element *src_last = src->last;

	src->first = NULL;
	src->last = NULL;

	struct nl_fifo_element *cur = src_first;
	while (cur != NULL) {
		cur->l = dest;
		cur = cur->next;
	}

	if (src->count > 0) {
		if (dest->last) {
			dest->last->next = src_first;
		} else {
			dest->first = src_first;
		}

		dest->last = src_last;
	}

	dest->count += src->count;
	src->count = 0;

	return dest->count;
}

/*
 * Returns a number less than, equal to, or greater than zero if the first
 * strlen(start) characters of str are less than, equal to, or greater than
 * start, as determined by strncmp().  Equivalent to calling strncmp(str,
 * start, strlen(start)).  Does not check for NULL parameters.
 */
int nl_strstart(const char *str, const char *start)
{
	return strncmp(str, start, strlen(start));
}

/*
 * Returns a number less than, equal to, or greater than zero if the final
 * strlen(end) characters of str are less than, equal to, or greater than end,
 * as determined by strcmp().  If strlen(str) is less than strlen(end), then
 * the result of calling strcmp() on both strings will be returned.  Does not
 * check for NULL parameters.  Both str and end should be shorter than the
 * maximum value of an ssize_t on this platform.
 */
int nl_strend(const char *str, const char *end)
{
	size_t offset = MAX_NUM((ssize_t)0, (ssize_t)strlen(str) - (ssize_t)strlen(end));
	return strcmp(str + offset, end);
}

/*
 * Sets (nonblock is nonzero) or clears (nonblock is zero) the O_NONBLOCK flag
 * on the given file descriptor.  Returns 0 on success, -1 on error.
 */
int nl_set_nonblock(int fd, int nonblock)
{
	int flags = fcntl(fd, F_GETFL);

	if(flags == -1) {
		ERRNO_OUT("Error reading current flags on fd %d", fd);
		return -1;
	}

	if(nonblock) {
		flags |= O_NONBLOCK;
	} else {
		flags &= ~O_NONBLOCK;
	}

	if(fcntl(fd, F_SETFL, flags)) {
		ERRNO_OUT("Error setting/clearing nonblock flag on fd %d", fd);
		return -1;
	}

	return 0;
}

/*
 * A hybrid between calloc() and realloc().  Uses realloc() to allocate or
 * resize the memory block at ptr from elem_size * old_count to elem_size *
 * count, clearing any newly added space to 0.  Does not overwrite the old
 * pointer if reallocation fails.  Does not perform any checking of parameters,
 * so take care to use consistent size and count values.
 *
 * If count is 0, free() is called on *ptr and NULL is returned.  If *ptr is
 * NULL, a new memory block will be allocated by realloc(), unless count is 0.
 *
 * Returns the new pointer and stores it in *ptr on success.  Returns NULL on
 * error, leaving *ptr and the errno value set by realloc() untouched.
 */
void *nl_crealloc(void **ptr, size_t elem_size, size_t old_count, size_t count)
{
	void *tmp;

	if(count == 0) {
		free(*ptr);
		*ptr = NULL;
		return NULL;
	}

	tmp = realloc(*ptr, elem_size * count);
	if(tmp == NULL) {
		return NULL;
	}

	if(count > old_count) {
		memset((char *)tmp + old_count * elem_size, 0, (count - old_count) * elem_size);
	}

	*ptr = tmp;

	return tmp;
}
