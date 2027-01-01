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

/*
 * The default foreground color if no explicit color is set and neither bold
 * nor faint intensity is active.
 */
const struct nl_term_color nl_term_default_foreground = NL_TERM_FOREGROUND_INITIALIZER;

#define NL_TERM_BOLD_INITIALIZER { \
	.r = 234, .g = 234, .b = 234, \
	.xterm256 = 15, \
	.ansi = 7, \
	.color_type = NL_TERM_COLOR_DEFAULT, \
}

#define NL_TERM_FAINT_INITIALIZER { \
	.r = 80, .g = 80, .b = 80, \
	.xterm256 = 7, \
	.ansi = 7, \
	.color_type = NL_TERM_COLOR_DEFAULT, \
}

/*
 * The default bold foreground color if no explicit color is set but color
 * intensity is set to bold.
 */
const struct nl_term_color nl_term_bold_foreground = NL_TERM_BOLD_INITIALIZER;

/*
 * The default faint foreground color if no explicit color is set, but color
 * intensity is set to faint.
 */
const struct nl_term_color nl_term_faint_foreground = NL_TERM_FAINT_INITIALIZER;

/*
 * The default background color if no explicit color is set.
 */
const struct nl_term_color nl_term_default_background = NL_TERM_BACKGROUND_INITIALIZER;

/*
 * Standard terminal colors in normal, bold, and faint intensities (0 through
 * 7), plus default colors for foreground (8) and background (9).
 */
const struct nl_term_color nl_term_standard_colors[3][10] = {
	[ NL_TERM_NORMAL ] = {
		[0] = {  36,  36,  36, 0, 0, NL_TERM_COLOR_STANDARD },
		[1] = { 204,  66,  66, 1, 1, NL_TERM_COLOR_STANDARD },
		[2] = { 104, 154,  51, 2, 2, NL_TERM_COLOR_STANDARD },
		[3] = { 196, 165,  42, 3, 3, NL_TERM_COLOR_STANDARD },
		[4] = {  61, 107, 164, 4, 4, NL_TERM_COLOR_STANDARD },
		[5] = { 116,  80, 123, 5, 5, NL_TERM_COLOR_STANDARD },
		[6] = {  63, 154, 154, 6, 6, NL_TERM_COLOR_STANDARD },
		[7] = { 158, 158, 158, 7, 7, NL_TERM_COLOR_STANDARD },

		// Default colors (foreground, background)
		[8] = NL_TERM_FOREGROUND_INITIALIZER,
		[9] = NL_TERM_BACKGROUND_INITIALIZER,
	},
	[ NL_TERM_BOLD ] = {
		[0] = {  70,  70,  70,  8, 0, NL_TERM_COLOR_STANDARD },
		[1] = { 225,  70,  70,  9, 1, NL_TERM_COLOR_STANDARD },
		[2] = { 138, 196,  81, 10, 2, NL_TERM_COLOR_STANDARD },
		[3] = { 205, 189,  83, 11, 3, NL_TERM_COLOR_STANDARD },
		[4] = {  85, 146, 207, 12, 4, NL_TERM_COLOR_STANDARD },
		[5] = { 173, 115, 167, 13, 5, NL_TERM_COLOR_STANDARD },
		[6] = {  78, 190, 190, 14, 6, NL_TERM_COLOR_STANDARD },
		[7] = { 234, 234, 234, 15, 7, NL_TERM_COLOR_STANDARD },

		[8] = NL_TERM_BOLD_INITIALIZER,
		[9] = NL_TERM_BACKGROUND_INITIALIZER,
	},
	[ NL_TERM_FAINT ] = {
		[0] = {  24,  24,  24, 0, 0, NL_TERM_COLOR_STANDARD },
		[1] = { 140,  41,  41, 1, 1, NL_TERM_COLOR_STANDARD },
		[2] = {  70, 100,  41, 2, 2, NL_TERM_COLOR_STANDARD },
		[3] = { 100,  87,  40, 3, 3, NL_TERM_COLOR_STANDARD },
		[4] = {  39,  78, 125, 4, 4, NL_TERM_COLOR_STANDARD },
		[5] = {  95,  65, 100, 5, 5, NL_TERM_COLOR_STANDARD },
		[6] = {  35,  80,  80, 6, 6, NL_TERM_COLOR_STANDARD },
		[7] = {  80,  80,  80, 7, 7, NL_TERM_COLOR_STANDARD },

		[8] = NL_TERM_BOLD_INITIALIZER,
		[9] = NL_TERM_BACKGROUND_INITIALIZER,
	},
};

// The 32 gray levels from xterm's 256-color palette starting at index 232.
// Reference: https://en.wikipedia.org/wiki/ANSI_escape_code#8-bit
const struct nl_term_color nl_term_xterm_grays[32] = {
	{ 0x08, 0x08, 0x08, 232, 0, NL_TERM_COLOR_XTERM256 },
	{ 0x12, 0x12, 0x12, 233, 0, NL_TERM_COLOR_XTERM256 },
	{ 0x1c, 0x1c, 0x1c, 234, 0, NL_TERM_COLOR_XTERM256 },
	{ 0x26, 0x26, 0x26, 235, 0, NL_TERM_COLOR_XTERM256 },
	{ 0x30, 0x30, 0x30, 236, 0, NL_TERM_COLOR_XTERM256 },
	{ 0x3a, 0x3a, 0x3a, 237, 0, NL_TERM_COLOR_XTERM256 },
	{ 0x44, 0x44, 0x44, 238, 0, NL_TERM_COLOR_XTERM256 },
	{ 0x4e, 0x4e, 0x4e, 239, 0, NL_TERM_COLOR_XTERM256 },
	{ 0x58, 0x58, 0x58, 240, 0, NL_TERM_COLOR_XTERM256 },
	{ 0x62, 0x62, 0x62, 241, 0, NL_TERM_COLOR_XTERM256 },
	{ 0x6c, 0x6c, 0x6c, 242, 0, NL_TERM_COLOR_XTERM256 },
	{ 0x76, 0x76, 0x76, 243, 0, NL_TERM_COLOR_XTERM256 },
	{ 0x80, 0x80, 0x80, 244, 0, NL_TERM_COLOR_XTERM256 },
	{ 0x8a, 0x8a, 0x8a, 245, 0, NL_TERM_COLOR_XTERM256 },
	{ 0x94, 0x94, 0x94, 246, 0, NL_TERM_COLOR_XTERM256 },
	{ 0x9e, 0x9e, 0x9e, 247, 0, NL_TERM_COLOR_XTERM256 },
	{ 0xa8, 0xa8, 0xa8, 248, 0, NL_TERM_COLOR_XTERM256 },
	{ 0xb2, 0xb2, 0xb2, 249, 0, NL_TERM_COLOR_XTERM256 },
	{ 0xbc, 0xbc, 0xbc, 250, 0, NL_TERM_COLOR_XTERM256 },
	{ 0xc6, 0xc6, 0xc6, 251, 0, NL_TERM_COLOR_XTERM256 },
	{ 0xd0, 0xd0, 0xd0, 252, 0, NL_TERM_COLOR_XTERM256 },
	{ 0xda, 0xda, 0xda, 253, 0, NL_TERM_COLOR_XTERM256 },
	{ 0xe4, 0xe4, 0xe4, 254, 0, NL_TERM_COLOR_XTERM256 },
	{ 0xee, 0xee, 0xee, 255, 0, NL_TERM_COLOR_XTERM256 },
};

// Xterm jumps from 0 to 95, then uses increments of 40, for the 6 values
// for R, G, or B in its 216-color cube for 256-color mode.
static const uint8_t xterm_rgb_values[6] = {
	0,
	95,
	135,
	175,
	215,
	255
};

/* Default terminal state, for use as an initializer. */
const struct nl_term_state nl_default_term_state = NL_TERM_STATE_INITIALIZER;

static void make_color_faint(struct nl_term_color *c)
{
	switch(c->color_type) {
		case NL_TERM_COLOR_DEFAULT:
			*c = nl_term_faint_foreground;
			break;

		case NL_TERM_COLOR_STANDARD:
			*c = nl_term_standard_colors[NL_TERM_FAINT][c->ansi];
			break;

		case NL_TERM_COLOR_XTERM256:
			// Xterm-256 colors 0..15 are standard and bold colors
			if (c->xterm256 < 8) {
				*c = nl_term_standard_colors[NL_TERM_FAINT][c->xterm256];
			} else if (c->xterm256 < 16) {
				*c = nl_term_standard_colors[NL_TERM_FAINT][c->xterm256 - 8];
			}
			break;

		default:
			// Do nothing for RGB colors
			break;
	}
}

static void make_color_intense(struct nl_term_color *c)
{
	switch(c->color_type) {
		case NL_TERM_COLOR_DEFAULT:
			*c = nl_term_bold_foreground;
			break;

		case NL_TERM_COLOR_STANDARD:
			*c = nl_term_standard_colors[NL_TERM_INTENSE][c->ansi];
			break;

		case NL_TERM_COLOR_XTERM256:
			if (c->xterm256 < 8) {
				*c = nl_term_standard_colors[NL_TERM_INTENSE][c->xterm256];
			}
			break;

		default:
			// Do nothing for RGB colors
			break;
	}
}

static void make_color_normal(struct nl_term_color *c)
{
	switch(c->color_type) {
		case NL_TERM_COLOR_DEFAULT:
			*c = nl_term_default_foreground;
			break;

		case NL_TERM_COLOR_STANDARD:
			*c = nl_term_standard_colors[NL_TERM_NORMAL][c->ansi];
			break;

		case NL_TERM_COLOR_XTERM256:
			if (c->xterm256 >= 8 && c->xterm256 < 16) {
				*c = nl_term_standard_colors[NL_TERM_NORMAL][c->xterm256 - 8];
			}
			break;

		default:
			// Do nothing for RGB colors
			break;
	}
}

// Used by the parser to update the foreground color when the bold/intensity setting changes.
static void set_color_intensity(struct nl_term_state *s)
{
	switch(s->intensity) {
		case NL_TERM_NORMAL:
			make_color_normal(&s->fg);
			break;

		case NL_TERM_INTENSE:
			make_color_intense(&s->fg);
			break;

		case NL_TERM_FAINT:
			make_color_faint(&s->fg);
			break;
	}
}

// Used in the parser to control whether an 8-bit or 24-bit color is written to the foreground or background.
enum target_color {
	FOREGROUND_COLOR,
	BACKGROUND_COLOR
};

// Used in the parser to keep track of what type of value is expected next.
enum color_parse_state {
	EXPECT_CONTROL,
	EXPECT_SEMICOLON,
	EXPECT_2_OR_5,
	EXPECT_XTERM_256,
	EXPECT_RED,
	EXPECT_GREEN,
	EXPECT_BLUE,
};

// Used by the parser to write an 8-bit or 24-bit color to the right field in the terminal state.
static void set_target_color(struct nl_term_state *s, enum target_color color_target, struct nl_term_color *c)
{
	if (color_target == BACKGROUND_COLOR) {
		s->bg = *c;
	} else {
		s->fg = *c;
	}
}

#define MAX_COLOR_PARSE_LENGTH (128 * 4) // More than enough room to include every code once
#define MAX_COLOR_PARSE_LOOPS (128 * 2) // Enough to include every code once (times two for semicolons)

/*
 * Parses an ANSI color sequence at the start of the given string.  Returns the
 * number of characters consumed, 0 if the sequence could not be parsed as an
 * ANSI color (thus no characters consumed), or -1 on error.
 *
 * The given terminal state will be updated with the changes described by the
 * escape sequence in s.  The state is only updated if a full, valid escape
 * sequence can be parsed.
 *
 * Example valid string prefixes (anything after the m is ignored):
 *     "\e[1m" -- turns on bold, returns 4
 *     "\e[35m" -- sets a purple/magenta foreground, returns 5
 *     "\e[38;2;128;128;128m" -- sets a dark gray 24-bit foreground, returns 19
 */
int nl_term_parse_ansi_color(char *s, struct nl_term_state *state)
{
	if (CHECK_NULL(s) || CHECK_NULL(state)) {
		return -1;
	}

	struct nl_term_state new_state = *state;

	if (s[0] != 0x1b || s[1] != '[') {
		// Not the beginning of an ANSI escape sequence.
		DEBUG_OUT("Missing escape and left-bracket at start of ANSI color sequence.\n");
		return 0;
	}

	// TODO: konsole ignores multiple sequential semicolons unless they're within a 256-color or 24-bit-color sequence; maybe we should do the same
	// TODO: maybe implement a maximum length to guard against extra-long adversarial inputs?

	char *ptr = s + 2;
	char *endptr = NULL;
	enum color_parse_state ps = EXPECT_CONTROL;
	enum color_parse_state next_ps = EXPECT_SEMICOLON;
	enum target_color color_target = FOREGROUND_COLOR;
	struct nl_term_color parse_color = nl_term_default_foreground;
	unsigned long n;
	unsigned int loops = 0;
	while(*ptr) {
		DEBUG_OUT("Color parsing offset %td ('%.4s...'), current state %d, next state %d\n", ptr - s, ptr, ps, next_ps);

		if (ptr - s > MAX_COLOR_PARSE_LENGTH) {
			DEBUG_OUT("Maximum ANSI color sequence length of %d exceeded\n", MAX_COLOR_PARSE_LENGTH);
			return 0;
		}

		if (loops > MAX_COLOR_PARSE_LOOPS) {
			ERROR_OUT("Maximum color sequence parsing loop count of %d exceeded; this may be a bug\n", MAX_COLOR_PARSE_LOOPS);
			return 0;
		}

		if (*ptr == 'm') {
			// End of sequence; update state and return number of characters in sequence
			DEBUG_OUT("Found end of ANSI color sequence.  Updating state.\n");
			*state = new_state;
			return ptr + 1 - s;
		}

		switch(ps) {
			case EXPECT_SEMICOLON:
				DEBUG_OUT("Looking for a semicolon.\n");

				if (*ptr != ';') {
					// This should have been a semicolon
					DEBUG_OUT("Expected a semicolon, saw '%c'.\n", *ptr);
					return 0;
				}
				ptr++;

				ps = next_ps;
				next_ps = EXPECT_CONTROL;
				break;

			case EXPECT_CONTROL:
				DEBUG_OUT("Looking for a control code.\n");

				next_ps = EXPECT_CONTROL;

				n = strtoul(ptr, &endptr, 10);
				if (endptr == NULL || endptr == ptr) {
					DEBUG_OUT("Did not find a number when looking for a control code.\n");
					return 0;
				}
				ptr = endptr;

				// I bet that some parsers and the original hardware just use the ones digit as a bit index to set or clear for 1..9 and 21..29
				switch(n) {
					case 0:
						DEBUG_OUT("Code 0, reset state\n");
						new_state = nl_default_term_state;
						break;

					case 1:
						DEBUG_OUT("Code 1, turn on bold\n");
						new_state.intensity = NL_TERM_INTENSE;
						set_color_intensity(&new_state);
						break;

					case 2:
						DEBUG_OUT("Code 2, turn on faint\n");
						new_state.intensity = NL_TERM_FAINT;
						set_color_intensity(&new_state);
						break;

					case 3:
						DEBUG_OUT("Code 3, turn on italic\n");
						new_state.italic = 1;
						break;

					case 4:
						DEBUG_OUT("Code 4, turn on underline\n");
						new_state.underline = 1;
						break;

					case 5:
						DEBUG_OUT("Code 5, turn on blink\n");
						new_state.blink = 1;
						break;

					case 7:
						DEBUG_OUT("Code 7, turn on reverse\n");
						new_state.reverse = 1;
						break;

					case 9:
						DEBUG_OUT("Code 9, turn on strikethrough\n");
						new_state.strikethrough = 1;
						break;

					case 22:
						DEBUG_OUT("Code 22, turn off bold or faint\n");
						new_state.intensity = NL_TERM_NORMAL;
						set_color_intensity(&new_state);
						break;

					case 23:
						DEBUG_OUT("Code 23, turn off italic\n");
						new_state.italic = 0;
						break;

					case 24:
						DEBUG_OUT("Code 24, turn off underline\n");
						new_state.underline = 0;
						break;

					case 25:
						DEBUG_OUT("Code 25, turn off blink\n");
						new_state.blink = 0;
						break;

					case 27:
						DEBUG_OUT("Code 27, turn off reverse\n");
						new_state.reverse = 0;
						break;

					case 29:
						DEBUG_OUT("Code 29, turn off strikethrough\n");
						new_state.strikethrough = 0;
						break;

					case 38:
						DEBUG_OUT("Code 38, special foreground color\n");
						ps = EXPECT_SEMICOLON;
						next_ps = EXPECT_2_OR_5;
						color_target = FOREGROUND_COLOR;
						break;

					case 39:
						DEBUG_OUT("Code 39, reset foreground color\n");
						new_state.fg = nl_term_default_foreground;
						set_color_intensity(&new_state);
						break;

					case 48:
						DEBUG_OUT("Code 48, special background color\n");
						ps = EXPECT_SEMICOLON;
						next_ps = EXPECT_2_OR_5;
						color_target = BACKGROUND_COLOR;
						break;

					case 49:
						DEBUG_OUT("Code 49, reset background color\n");
						new_state.bg = nl_term_default_background;
						break;

					default:
						// Handle standard colors, ignore unsupported values
						if (n >= 30 && n <= 37) {
							DEBUG_OUT("Code %lu, set foreground color %lu\n", n, n - 30);
							new_state.fg = nl_term_standard_colors[new_state.intensity][n - 30];
						} else if (n >= 40 && n <= 47) {
							DEBUG_OUT("Code %lu, set background color %lu\n", n, n - 40);
							new_state.bg = nl_term_standard_colors[NL_TERM_NORMAL][n - 40];
						} else {
							DEBUG_OUT("Unknown code %lu, ignoring.\n", n);
						}

						break;
				}

				ps = EXPECT_SEMICOLON;
				break;

			case EXPECT_2_OR_5:
				DEBUG_OUT("Looking for 2 for RGB, or 5 for xterm-256.\n");

				// If we see 2, expect a 24-bit color.  If we see 5, expect an xterm color.
				// For other values, xterm ignores them, while konsole resets the color and treats the
				// value as a standard control code.  Let's do what xterm does.
				n = strtoul(ptr, &endptr, 10);
				if (endptr == NULL || endptr == ptr) {
					DEBUG_OUT("Did not find a number when looking for 2 (RGB) or 5 (8-bit) after 38 (foreground) or 48 (background).\n");
					return 0;
				}
				ptr = endptr;

				switch(n) {
					case 2:
						// RGB color
						DEBUG_OUT("Code 2, RGB.\n");
						next_ps = EXPECT_RED;
						parse_color.xterm256 = 0;
						parse_color.ansi = 0;
						parse_color.color_type = NL_TERM_COLOR_RGB;
						break;

					case 5:
						// Xterm 256 color
						DEBUG_OUT("Code 5, xterm-256.\n");
						next_ps = EXPECT_XTERM_256;
						parse_color.ansi = 0;
						parse_color.color_type = NL_TERM_COLOR_XTERM256;
						break;

					default:
						// Ignore anything else like xterm seems to do
						DEBUG_OUT("Ignoring unexpected color type %lu\n", n);
						next_ps = EXPECT_CONTROL;
						break;
				}

				ps = EXPECT_SEMICOLON;
				break;

			case EXPECT_XTERM_256:
				DEBUG_OUT("Looking for an xterm-256color color index\n");

				n = strtoul(ptr, &endptr, 10);
				if (endptr == NULL || endptr == ptr) {
					DEBUG_OUT("Did not find a number when looking for an 8-bit xterm 256-color color index.\n");
					return 0;
				}
				ptr = endptr;

				n %= 256;

				if (n < 8) {
					parse_color = nl_term_standard_colors[NL_TERM_NORMAL][n];
				} else if (n < 16) {
					parse_color = nl_term_standard_colors[NL_TERM_INTENSE][n - 8];
				} else if (n < 232) {
					uint8_t rgb = n - 16;
					parse_color = (struct nl_term_color){
						.r = xterm_rgb_values[rgb / 36],
						.g = xterm_rgb_values[(rgb / 6) % 6],
						.b = xterm_rgb_values[rgb % 6],

						.xterm256 = n,

						.color_type = NL_TERM_COLOR_XTERM256,
					};
				} else {
					parse_color = nl_term_xterm_grays[n - 232];
				}

				parse_color.color_type = NL_TERM_COLOR_XTERM256;

				set_target_color(&new_state, color_target, &parse_color);

				ps = EXPECT_SEMICOLON;
				next_ps = EXPECT_CONTROL;
				break;

			case EXPECT_RED:
			case EXPECT_GREEN:
			case EXPECT_BLUE:
				DEBUG_OUT("Looking for an RGB color component: %s\n",
						ps == EXPECT_RED ? "red" :
						ps == EXPECT_GREEN ? "green" :
						ps == EXPECT_BLUE ? "blue" :
						"BUG"
						);

				n = strtoul(ptr, &endptr, 10);
				if (endptr == NULL || endptr == ptr) {
					DEBUG_OUT("Did not find a number when looking for an 8-bit RGB color component.\n");
					return 0;
				}
				ptr = endptr;

				n %= 256;

				switch (ps) {
					default:
					case EXPECT_RED:
						parse_color.r = n;
						next_ps = EXPECT_GREEN;
						break;

					case EXPECT_GREEN:
						parse_color.g = n;
						next_ps = EXPECT_BLUE;
						break;

					case EXPECT_BLUE:
						parse_color.b = n;
						set_target_color(&new_state, color_target, &parse_color);
						next_ps = EXPECT_CONTROL;
						break;
				}

				ps = EXPECT_SEMICOLON;
				break;
		}
	}

	// No 'm' was found before the end of the string, so don't consume any characters.
	DEBUG_OUT("End of string was reached before finding terminating 'm' character.\n");
	return 0;
}
