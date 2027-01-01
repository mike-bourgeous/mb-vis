/*
 * The few parts of nlutils (https://github.com/nitrogenlogic/nlutils) used by
 * the visualization code.
 *
 * Copyright (C)2009-2022 Mike Bourgeous.  nlutils is released under the AGPLv3;
 * its author released these parts under this project's license (see LICENSE).
 */
#ifndef MB_VIS_NLUTILS_H_
#define MB_VIS_NLUTILS_H_

#include <execinfo.h>
#include <stdio.h>
#include <sys/types.h>

#define ARRAY_SIZE(array) (sizeof((array)) / sizeof((array)[0]))

#define MIN_NUM(x, y) ((x) < (y) ? (x) : (y))
#define MAX_NUM(x, y) ((x) > (y) ? (x) : (y))
#define CLAMP(min, max, x) (MAX_NUM((min), MIN_NUM((max), (x))))

// Prints an error and evaluates to 1 if o is NULL, or to 0 otherwise.
#define CHECK_NULL(o) ( (o) == NULL ? ( fprintf(stderr, "\e[0;1m%s:%d: %s(): \"%s\" is null.\e[0m\n", \
				__FILE__, __LINE__, __func__, #o), 1 ) : 0 )

// Prints a backtrace to the given FILE *.
#define NL_PRINT_TRACE(outfile) do { \
	void *bk_trace[50]; \
	fflush(outfile); \
	backtrace_symbols_fd(bk_trace, backtrace(bk_trace, ARRAY_SIZE(bk_trace)), fileno(outfile)); \
} while(0)

/*
 * Internal FIFO data structure.  Fields should not be modified by the user,
 * and only count should be read.
 */
struct nl_fifo_element;
struct nl_fifo {
	struct nl_fifo_element *first;	// First will always have a valid element, or NULL
	struct nl_fifo_element *last;	// Last may have invalid data if count==0
	unsigned int count;
};

/*
 * Constant used by nl_fifo_next() to indicate an error condition.
 */
extern const struct nl_fifo_element * const nl_fifo_error;

struct nl_fifo *nl_fifo_create(void);
void nl_fifo_destroy(struct nl_fifo *l);
int nl_fifo_put(struct nl_fifo *l, void *data);
void *nl_fifo_get(struct nl_fifo *l);
int nl_fifo_remove(struct nl_fifo *l, void *data);
void *nl_fifo_next(struct nl_fifo *l, const struct nl_fifo_element **iter);
void nl_fifo_clear_cb(struct nl_fifo *l, void (*cb)(void *el, void *user_data), void *user_data);
unsigned int nl_fifo_remove_start(struct nl_fifo *l, unsigned int count, void (*cb)(void *el, void *user_data), void *user_data);
unsigned int nl_fifo_remove_end(struct nl_fifo *l, unsigned int count, void (*cb)(void *el, void *user_data), void *user_data);
unsigned int nl_fifo_concat_start(struct nl_fifo *src, struct nl_fifo *dest);
unsigned int nl_fifo_concat_end(struct nl_fifo *src, struct nl_fifo *dest);
int nl_strstart(const char *str, const char *start);
int nl_strend(const char *str, const char *end);
int nl_set_nonblock(int fd, int nonblock);
void *nl_crealloc(void **ptr, size_t elem_size, size_t old_count, size_t count);

#endif /* MB_VIS_NLUTILS_H_ */
