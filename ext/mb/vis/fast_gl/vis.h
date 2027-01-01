/*
 * Definitions for the visualization layer.
 * (C)2022 Mike Bourgeous
 */
#ifndef HT_VIS_H_
#define HT_VIS_H_

#include "fast_gl.h"

#include <sys/types.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <errno.h>

#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "freetype.h"
#include "nlutils.h"

#ifndef MIN
# define MIN(a, b) MIN_NUM(a, b)
#endif
#ifndef MAX
# define MAX(a, b) MAX_NUM(a, b)
#endif

#ifdef DEBUG
# define DEBUG_UNUSED
#else
# define DEBUG_UNUSED __attribute__((unused))
#endif

#define TODO() do { ERROR_OUT("\e[33mTODO: implement %s\e[0m\n", __func__); abort(); } while(0)

// 4-vector representing a coordinate in 3D+1 space, or an RGBA color.
struct vis_vec4 {
	union {
		float v[4];
		struct {
			float x, y, z, w;
		};
		struct {
			float r, g, b, a;
		};
	};
};

// Column-major 4x4 matrix
struct vis_mat4 {
	union {
		float v[16]; // column-major values in 1d array
		float c[4][4]; // [col][row] 2d array
		struct {
			// Basis column vectors
			struct vis_vec4 x, y, z, w;
		};
	};
};

enum draw_mode {
	DRAW_INVALID = -100,
	DRAW_CURRENT = -2,
	DRAW_DEFAULT = -1,
	DRAW_POINTS = GL_POINTS,
	DRAW_LINES = GL_LINE_STRIP,
	DRAW_TRIANGLES = GL_TRIANGLE_STRIP,
	DRAW_FAN = GL_TRIANGLE_FAN,
	DRAW_QUADS = GL_QUAD_STRIP,
};

enum grid_mode {
	GRID_DEFAULT = -1,
	GRID_CUBE = 0,
	GRID_PLANE,
	GRID_WALL,
	GRID_POLAR,
	GRID_NONE,
	GRID_FIRST = GRID_CUBE,
	GRID_LAST = GRID_NONE,
	GRID_INIT = GRID_WALL,
};

enum axes_mode {
	AXES_DEFAULT = -1,
	AXES_NORMAL = 0,
	AXES_WALL,
	AXES_NONE,
	AXES_FIRST = AXES_NORMAL,
	AXES_LAST = AXES_NONE,
	AXES_INIT = AXES_WALL,
};

// Color modes for datasets (powers of 2 may be ORed together)
enum color_mode {
	COLOR_NORMAL = 0, // Datapoint colors are drawn unchanged
	COLOR_HUE = 1,    // Datapoint colors are multiplied by a hue scale going from green to violet
	COLOR_FADE = 2,   // Datapoint alpha fades to 0 at subset end
	COLOR_HUE_FADE = 3,
	COLOR_ALPHA = 4,  // Use normal alpha blending instead of additive blending
};

// The type of drawing command (data point, break/mode change, extra grid, or extra axes)
// struct dataset supersedes most uses of types other than POINT_DATA.
enum point_type {
	POINT_DATA,
	POINT_BREAK,
	POINT_GRID,
	POINT_AXES,
};

// Represents a single point of data sent to GL
struct datapoint {
	float x, y, z; // Data point location in 3D space (TODO: polar?  cylindrical?)
	float r, g, b, a; // Data point color
	uint32_t disconnect; // Whether to connect to the previous point in lines or quads mode
} __attribute__((packed));

// Represents a break in data and an optional change in drawing mode for one subset of data
struct breakpoint {
	enum draw_mode mode; // The draw mode to use for the next subset
	float thickness; // Width of points and lines (glPointSize/glLineWidth) (negative for unset)
};

struct grid {
	enum grid_mode mode;

	float alpha; // Alpha multiplier applied to entire grid

	float line_size; // thickness of grid lines

	float r, g, b; // Grid base color

	// For polar grids, arcs center on (xcenter, ycenter), with xstep and
	// ystep determining radii and aspect ratio of arcs.
	float xmin, xcenter, xmax, xstep;
	float ymin, ycenter, ymax, ystep;
	float zmin, zcenter, zmax, zstep;

	unsigned int left_wall; // negative X fill
	unsigned int right_wall; // positive X fill
	unsigned int back_wall; // positive Z fill
	unsigned int front_wall; // negative Z fill
	unsigned int bottom_wall; // negative Y fill
	unsigned int top_wall; // positive Y fill

	unsigned int hidden_lines; // whether to show dashed lines for hidden grid lines
};

struct axes {
	enum axes_mode mode;

	float alpha;

	float xmin, xcenter, xmax, xstep;
	float ymin, ycenter, ymax, ystep;
	float zmin, zcenter, zmax, zstep;

	unsigned int x_axis; // X axis visible
	unsigned int y_axis; // Y axis visible
	unsigned int z_axis; // Z axis visible

	char x_label[16];
	char y_label[16];
	char z_label[16];

	unsigned int hidden_lines; // whether to show dashed lines for hidden axes
};

struct point {
	enum point_type point_type;
	union {
		struct datapoint p;
		struct breakpoint b;
		struct grid g;
		struct axes a;
	};
};

enum label_mode {
	LABEL_XYZ, // Label an absolute point in space
	LABEL_INDEX, // Label an indexed point in the total dataset (label will not be drawn if index is out of range or out of current subset)
	LABEL_SUBSET, // Label an indexed point in the current subset (label will not be drawn if index is out of range)
};

struct label {
	enum label_mode mode;

	union {
		struct {
			float x, y, z; // Point to label in LABEL_XYZ mode
		};
		struct {
			ssize_t index; // Index to label in other modes (negative means index from end)
		};
	};

	float r, g, b, a; // Color of the label
	float marker; // How to mark the label (0 for no mark, 1+ for a point of given diameter)

	unsigned int right:1; // 0 for left-aligned or centered, 1 for right aligned
	unsigned int center:1; // 0 for left-aligned, 1 for horizontally centered
	unsigned int vcenter:1; // 0 for top-aligned, 1 for vertically centered
	unsigned int bottom:1; // 0 for top-aligned or centered, 1 for bottom aligned
	unsigned int shadow:1; // 1 to draw a shadow
	unsigned int rotate:1; // 1 to allow labels to rotate when the camera rotates
	unsigned int small:1; // 1 to scale text by 0.5
	unsigned int large:1; // 1 to scale text by 2 (takes precedence over small)
	unsigned int mono:1; // 1 to use a fixed-width/monospace font

	char *text; // Text of the label
};

enum vector_axis {
	VECTOR_X_AXIS,
	VECTOR_Y_AXIS,
	VECTOR_Z_AXIS
};

// Which transforms vis_jump_dataset finishes right away
enum vis_jump {
	JUMP_VISIBLE = 1,
	JUMP_POSITION = 2,
	JUMP_SCALE = 4,
	JUMP_ROTATION = 8,
	JUMP_PRE_ROTATION = 16,
	JUMP_ALL = 31,
};

// IDs of datasets that always exist (also 0)
#define VIS_SCRATCH_ID -1
#define VIS_OVERLAY_ID -100

// Clipping volume for a dataset, in dataset coordinate space
struct clip {
	float xmin, xmax;
	float ymin, ymax;
	float zmin, zmax;

	unsigned int have_xmin:1, have_xmax:1;
	unsigned int have_ymin:1, have_ymax:1;
	unsigned int have_zmin:1, have_zmax:1;

	unsigned int clip_labels:1;
};

struct dataset {

	int id;                    // User-assigned dataset ID (negative means overlay camera/no rotation)

	struct dataset *parent;    // The parent dataset, or NULL if a top-level dataset (the default)
	struct nl_fifo *children;  // Child datasets
	uint64_t last_frame;       // Last-drawn frame (used to detect parent/child cycles)

	float visible;             // Whether the dataset should be shown, and opacity if so (0..1)

	float idle_speed;          // Speed of the idle animation; 1.0 is normal speed

	enum color_mode color_mode; // Color blending mode
	enum draw_mode default_mode; // Drawing mode when no mode-changing points exist
	float thickness;           // Line and point size
	GLenum depth_func;         // Depth test function (defaults to GL_ALWAYS)
	uint32_t clear_depth:1;    // Clear depth buffer before drawing dataset if nonzero

	uint32_t stipple:1;        // Whether to enable line stippling
	uint32_t debug_next:1;     // If 1, prints extra debug info the next time the dataset is drawn

	struct point *points;      // Array of datapoints
	size_t num_points;         // Full size of point array
	size_t num_valid_points;   // Number of actual points in array (<= num_points)
	struct nl_fifo *labels;    // List of labels

	int points_changed;        // Whether points changed since the draw list was made
	struct draw_list *draw_list; // See vis_points.c; NULL until first drawn

	struct grid grid;          // Base grid and axes
	struct axes axes;
	struct grid *current_grid; // Active extra grid/axes from points
	struct axes *current_axes;
	unsigned int has_grid;
	unsigned int has_axes;

	// Point spacing
	int off_incr; // number of points between spacings
	float xoff, yoff, zoff; // per-n-point spacing (resets on breaks, grids, and axes)

	// Vectors (sticks from an axis to a selection of points, relative to subset)
	enum vector_axis vector_axis;
	ssize_t vector_offset;
	ssize_t vector_interval;
	float vector_thickness; // Line thickness; < 1 uses dataset thickness

	// Draw a subset of points
	ssize_t subset_start;
	ssize_t subset_length;

	// Transformation
	float x, y, z;
	float pre_xrot, pre_yrot, pre_zrot; // Rotation in object space for local transformations independent of dataset overall rotation
	float xscale, yscale, zscale;
	float xrot, yrot, zrot;

	// Smoothed transformation and visibility
	float s_visible;
	float s_x, s_y, s_z;
	float s_pre_xr, s_pre_yr, s_pre_zr;
	float s_xs, s_ys, s_zs;
	float s_xr, s_yr, s_zr;

	// Clipping region
	struct clip clip;
};

struct camera_state {
	float xtrans, ytrans;
	float yspan; // Reference visible height at Z=0
	float xscale, yscale, zscale; // TODO: move scaling into datasets? (also give datasets rotation)
	float xrot, yrot, zrot; // applied in order x, y, z
	float xrv, yrv, zrv; // rotational velocities
	float fov; // base field of view (for which z=0 will be preserved)
	float zoom; // positive or negative exponent of zoom factor applied to fov
};

#define CAM_BUF_SIZE 30
struct camera {
	struct camera_state orig; // camera state set by camera commands (for reverting from UI changes)
	struct camera_state input; // target unsmoothed camera state
	struct camera_state sum; // running total for moving average
	struct camera_state buffer[CAM_BUF_SIZE]; // moving average buffer
	size_t buf_ptr; // current read/write position in buffer
};

#define MAX_DATASET_SCROLL 10
struct visualization_state {
	// Label fonts
	glhtui_glyphset *label_font;
	glhtui_glyphset *mono_font;

	// Drawing state
	uint64_t frame; // 2**31 frames@120Hz is 207 days; might want to run longer than that some day
	uint64_t draw_frame; // frame is for update calls; draw_frame is for draw calls
	enum draw_mode default_mode;
	struct grid grid;
	struct axes axes;

	struct camera camera;

	// Loaded data
	struct dataset overlay; // not included in *datasets
	struct dataset current_data; // dataset 0 in *datasets
	struct nl_fifo *datasets; // dataset 0 is always current_data

	// Incoming data (double buffer)
	struct dataset new_data;

	// Reading modes
	int read_enabled; // negative to read a number of frames then stop
	int lock_frames; // if set, one GL frame will be drawn per dataframe (BEGIN command or FRAME command)
	int frame_delay; // if positive, this many frames will render without reading any data (DELAY command)

	// Input event states
	ssize_t dataset_scroll_accel; // acceleration for dataset scrolling per frame
	ssize_t dataset_scroll; // velocity for dataset scrolling per frame
};

/* From vis.c */
extern struct visualization_state vis_state;

int vis_init(void);
void vis_cleanup(void);
void vis_update(void);
void vis_draw(void);

/* From grid.c */
void vis_draw_grid_and_axes(struct dataset *data, struct grid *g, struct axes *a, float base_alpha);
void vis_reset_grid(struct grid *g);
void vis_reset_axes(struct axes *a);
void vis_debug_grid(struct grid *g, int forced);
void vis_debug_axes(DEBUG_UNUSED struct axes *a, int forced);

/* From camera.c */
void vis_init_camera(struct camera *camera);
void vis_reset_camera(struct camera *camera);
void vis_restore_camera(struct camera *camera);
void vis_set_camera_fov(struct camera *camera, float fov);
void vis_set_camera_pos(struct camera *camera, float xtrans, float ytrans, float ztrans);
void vis_set_camera_rot(struct camera *camera, float xrot, float yrot, float zrot);
void vis_set_camera_zoom(struct camera *camera, float zoom);
void vis_set_camera_spin(struct camera *camera, int xrv, int yrv, int zrv);
void vis_move_camera(struct camera *camera, int x, int y, int z);
void vis_rotate_camera(struct camera *camera, int xr, int yr, int zr);
void vis_spin_camera(struct camera *camera, int xrv, int yrv, int zrv);
void vis_scale_camera(struct camera *camera, int xs, int ys, int zs);
void vis_zoom_camera(struct camera *camera, int increments);
void vis_bump_fov(struct camera *camera, int increments);
void vis_update_camera(struct camera *camera);
void vis_apply_camera(struct camera *camera, int apply_zoom, int apply_scale, int apply_rotation, int apply_translation);
void vis_unapply_scalerot(struct camera *camera, int scale, int rot);
void vis_log_camera_state(struct camera_state *camera);

/* From dataset.c */
void vis_init_dataset(struct dataset *data, int id);
void vis_clear_dataset(struct dataset *data);
void vis_reset_dataset(struct dataset *data);
void vis_cleanup_dataset(struct dataset *data);
void vis_free_dataset(struct dataset *data);
void vis_clear_datasets(void);
int vis_grow_dataset(struct dataset *data, size_t increment);

struct dataset *vis_find_existing_dataset(int id);
struct dataset *vis_find_or_create_dataset(int id);

void vis_add_label(struct dataset *data, struct label *label);

void vis_copy_dataset(struct dataset *src, struct dataset *dest);
void vis_push_dataset(struct dataset *src, struct dataset *dest);
void vis_push_dataset_points(struct dataset *src, struct dataset *dest);
void vis_push_dataset_labels(struct dataset *src, struct dataset *dest);
void vis_concat_dataset_labels(struct dataset *src, struct dataset *dest, int prepend, int shift);

void vis_set_dataset_offset(struct dataset *data, int incr, float x, float y, float z);
void vis_set_dataset_vectors(struct dataset *data, enum vector_axis axis, ssize_t offset, ssize_t interval, float thickness);

int vis_dataset_subset_enabled(struct dataset *data);
void vis_set_dataset_subset(struct dataset *data, ssize_t start, ssize_t length);
void vis_scroll_dataset_subsets(ssize_t increment);

void vis_set_dataset_grid(struct dataset *data, struct grid *grid, int preserve_color);
void vis_set_dataset_grid_color(struct dataset *data, float r, float g, float b, float a);
void vis_set_dataset_axes(struct dataset *data, struct axes *axes);

void vis_jump_dataset(struct dataset *data, enum vis_jump which);
void vis_move_dataset(struct dataset *data, int relative, float x, float y, float z);
void vis_scale_dataset(struct dataset *data, int relative, float xs, float ys, float zs);
void vis_rotate_dataset(struct dataset *data, int relative, int immediate, float xr, float yr, float zr);
void vis_pre_rotate_dataset(struct dataset *data, int immediate, float xr, float yr, float zr);
void vis_reset_dataset_transform(struct dataset *data);
void vis_unapply_dataset_scalerot(struct dataset *data, int scale, int rot);

void vis_set_dataset_parent(struct dataset *data, struct dataset *parent);
int vis_dataset_in_cycle(struct dataset *data);

void vis_reset_dataset_clip(struct dataset *data);
void vis_set_dataset_clip(struct dataset *data, const struct clip *clip);

void vis_set_dataset_visible(struct dataset *data, float visible);
void vis_set_dataset_idle_speed(struct dataset *data, float speed);
void vis_set_dataset_draw_mode(struct dataset *data, enum draw_mode mode);
void vis_set_dataset_thickness(struct dataset *data, float thickness);
void vis_set_dataset_color_mode(struct dataset *data, enum color_mode mode);
void vis_set_dataset_depth_func(struct dataset *data, GLenum depth_func, unsigned int clear);
void vis_set_dataset_stipple(struct dataset *data, int enabled);

void vis_set_dataset_points(struct dataset *data, const struct datapoint *points, size_t count);
int vis_append_points(struct dataset *data, const struct datapoint *points, size_t count);
int vis_prepend_points(struct dataset *data, const struct datapoint *points, size_t count);

void vis_append_dataset(struct dataset *src, struct dataset *dest);
void vis_append_shift_dataset(struct dataset *src, struct dataset *dest);
void vis_prepend_dataset(struct dataset *src, struct dataset *dest);
void vis_prepend_shift_dataset(struct dataset *src, struct dataset *dest);
void vis_dataset_remove_start(struct dataset *data, size_t count);
void vis_dataset_remove_end(struct dataset *data, size_t count);

struct vis_mat4 vis_dataset_transform(struct dataset *data);
void vis_debug_dataset(struct dataset *data, int forced, int show_modelview);
void vis_draw_label(struct dataset *data, struct label *l, float base_alpha);
void vis_draw_dataset(struct dataset *data, float base_alpha);
void vis_update_dataset(struct dataset *d);
void vis_update_datasets(void);

/* From vis_points.c */
void vis_set_depth_mode(struct dataset *data);
void vis_draw_points(struct dataset *data, float base_alpha);
void vis_draw_idle_animation(struct dataset *data, float base_alpha);
void vis_free_draw_list(struct dataset *data);
void vis_cleanup_points(void);

/* From vis_event.c */
void vis_process_event(const struct input_event *event);

/* From command.c */
void vis_read_commands(void);

/* From vis_queue.c */
struct vis_state_request;

struct vis_item {
	struct vis_item *next;
	struct vis_state_request *request; // If not NULL, copies the state instead of running a command
	void (*run)(const void *data, size_t bytes); // If not NULL, called with the data in the window's thread
	size_t bytes; // Size of the data
	size_t capacity; // Space for data
	size_t num_points; // Number of struct datapoint in the data, or 0 if it's a line of text
	char data[];
};

enum vis_queue_result {
	VIS_QUEUE_INTERRUPTED,
	VIS_QUEUE_ADDED,
	VIS_QUEUE_FULL,
	VIS_QUEUE_CLOSED,
};

// Items to add to the queue all at once
struct vis_queue_write {
	struct vis_item *first, *last;
	size_t count;
	size_t bytes;
	const struct timespec *deadline; // When to stop waiting for space (CLOCK_MONOTONIC), or NULL
	int nowait; // Add the items even if the queue is full
	int interrupted;
	enum vis_queue_result result;
};

struct vis_item *vis_queue_alloc(size_t bytes, size_t num_points);
void vis_queue_append(struct vis_queue_write *w, struct vis_item *item);
struct vis_item *vis_queue_resize(struct vis_queue_write *w, size_t capacity);
void vis_queue_free(struct vis_item *first);
void vis_queue_open(void);
void vis_queue_close(void);
void vis_queue_push(struct vis_queue_write *w);
void vis_queue_interrupt(struct vis_queue_write *w);
struct vis_item *vis_queue_take(void);
size_t vis_queue_count(void);
int vis_queue_wait(void);

/* From vis_state.c */
void vis_answer_state_request(struct vis_state_request *request);
void vis_cancel_state_request(struct vis_state_request *request);
VALUE ruby_state(int argc, VALUE *argv, VALUE self);

/* From vis_push.c */
int set_deadline(struct timespec *deadline, VALUE timeout);
void push_write(struct vis_queue_write *w, int keep_gvl);
VALUE push_items(void (*append)(struct vis_queue_write *w, VALUE data), VALUE data, VALUE timeout);
struct vis_item *push_new_item(struct vis_queue_write *w, size_t bytes);
void *push_extend_item(struct vis_queue_write *w, size_t bytes);
VALUE cast_points(VALUE points, size_t *count);
void copy_points(struct datapoint *out, VALUE points, size_t count);
VALUE ruby_push(int argc, VALUE *argv, VALUE self);
VALUE ruby_pending(VALUE self);

/* From vis_changes.c */
struct vis_name {
	const char *name; // NULL for the end of a list
	int value;
	ID id; // See vis_init_changes
};

extern struct vis_name vis_draw_modes[];
extern struct vis_name vis_color_modes[];
extern struct vis_name vis_depth_funcs[];
extern struct vis_name vis_axis_names[];

void vis_init_changes(void);

VALUE vis_name_symbol(const struct vis_name *names, int value);
VALUE ruby_update_datasets(int argc, VALUE *argv, VALUE self);

/* From util.c */
float vis_clamp_angle(float angle, float *overage_out);
float atan2_degrees(float y, float x);
float linear_to_db(float amp);
float db_to_linear(float amp);
float random_float(float min, float max);
double wrap_float(double x, double y);
void hsv_to_rgb(float h, float s, float v, float *r, float *g, float *b);

/* From mat.c */
extern const struct vis_mat4 vis_mat4_ident;
extern const struct vis_mat4 vis_mat4_nan;
extern const struct vis_vec4 vis_vec4_x;
extern const struct vis_vec4 vis_vec4_y;
extern const struct vis_vec4 vis_vec4_z;

ssize_t vis_vec_print(FILE *f, struct vis_vec4 v);
char *vis_vec_to_s(struct vis_vec4 v);

ssize_t vis_mat_print(FILE *f, struct vis_mat4 m);
char *vis_mat_to_s(struct vis_mat4 m);

int vis_mat_equalish(struct vis_mat4 a, struct vis_mat4 b, float range);
int vis_vec_equalish(struct vis_vec4 a, struct vis_vec4 b, float range);
struct vis_mat4 vis_mat_scale(struct vis_mat4 m, float c);
struct vis_vec4 vis_vec_scale(struct vis_vec4 v, float c);
struct vis_mat4 vis_mat_mult(struct vis_mat4 a, struct vis_mat4 b);
struct vis_vec4 vis_mat_mult_vec(struct vis_mat4 m, struct vis_vec4 v);
struct vis_mat4 vis_mat_invert(struct vis_mat4 m);

struct vis_mat4 vis_mat_x_rotation(float theta);
struct vis_mat4 vis_mat_y_rotation(float theta);
struct vis_mat4 vis_mat_z_rotation(float theta);
struct vis_mat4 vis_mat_xyz_rotation(float x, float y, float z);
struct vis_vec4 vis_mat_xyz_from_rotation(struct vis_mat4 m);
struct vis_vec4 vis_vec_reverse_rotation(float x, float y, float z);

struct vis_mat4 vis_mat_xyz_scale(float x, float y, float z);
struct vis_mat4 vis_mat_xyz_translation(float x, float y, float z);


#endif /* HT_VIS_H_ */
