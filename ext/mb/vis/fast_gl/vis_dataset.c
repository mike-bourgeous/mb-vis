/*
 * Dataset handling (a group of data with display location, grid, and axes)
 * (C)2022 Mike Bourgeous
 */
#include "vis.h"

#define MIN_DATASET_SIZE 500
#define MIN_DATASET_INCREMENT 100 // Grow by at least INCREMENT
#define MIN_DATASET_FACTOR 16 // Grow by at least (size / FACTOR)

#define DATASET_SMOOTH_FACTOR 0.9 // Filter coefficients for transform smoothing

#define DSET_LOCK_READ(dataset) do { \
	int ds_l_rd_ret_ = pthread_rwlock_rdlock(&dataset->lock); \
	if (ds_l_rd_ret_) { \
		ERROR_OUT("\e[33mError obtaining read lock on %s dataset %p with id %d for %s: %d (%s)\n", \
			#dataset, dataset, dataset->id, __func__, ds_l_rd_ret_, strerror(ds_l_rd_ret_)); \
		fprintf(stderr, "\e[1;31m"); \
		NL_PRINT_TRACE(stderr); \
		fprintf(stderr, "\e[0m"); \
	} \
} while (0)

#define DSET_LOCK_WRITE(dataset) do { \
	DEBUG_OUT("Locking dataset %d for writing\n", dataset->id); \
	int ds_l_wr_ret_ = pthread_rwlock_wrlock(&dataset->lock); \
	if (ds_l_wr_ret_) { \
		ERROR_OUT("\e[33mError obtaining write lock on %s dataset %p with id %d for %s: %d (%s)\n", \
			#dataset, dataset, dataset->id, __func__, ds_l_wr_ret_, strerror(ds_l_wr_ret_)); \
		fprintf(stderr, "\e[1;31m"); \
		NL_PRINT_TRACE(stderr); \
		fprintf(stderr, "\e[0m"); \
	} \
} while (0)

#define DSET_LOCK_READ_WRITE(src, dest) do { \
	DSET_LOCK_WRITE(dest); \
	DSET_LOCK_READ(src); \
} while (0)

#define DSET_LOCK_WRITE_WRITE(src, dest) do { \
	DSET_LOCK_WRITE(dest); \
	DSET_LOCK_WRITE(src); \
} while (0)

#define DSET_UNLOCK(dataset) do { \
	DEBUG_OUT("Unlocking dataset %d\n", dataset->id); \
	int ds_ul_ret_ = pthread_rwlock_unlock(&dataset->lock); \
	if (ds_ul_ret_) { \
		ERROR_OUT("Error unlocking %s dataset %p with id %d after %s: %d (%s)\n", \
			#dataset, dataset, dataset->id, __func__, ds_ul_ret_, strerror(ds_ul_ret_)); \
	} \
} while (0)

#define DSET_UNLOCK_UNLOCK(src, dest) do { \
	DSET_UNLOCK(src); \
	DSET_UNLOCK(dest); \
} while (0)

// Passed to nl_fifo_clear_cb in vis_push_dataset, copy_dataset, etc.
static void destroy_label_cb(void *element, __attribute__((unused)) void *user_data)
{
	struct label *l = element;
	free(l->text);
	l->text = NULL;
	free(l);
}

// Creates the label fifo if it's not already present.  Returns nonzero if
// there was an error.
static int setup_labels(struct dataset *data)
{
	if (data->labels == NULL) {
		data->labels = nl_fifo_create();
		if (data->labels == NULL) {
			ERROR_OUT("Error creating list of labels\n");
			return -1;
		}
	}

	return 0;
}

// Grows the dataset if the new size is larger.  Never shrinks the dataset.
static int realloc_dataset(struct dataset *data, size_t size)
{
	size = MAX_NUM(MIN_DATASET_SIZE, size);

	if (size > data->num_points || data->points == NULL) {
		if(!nl_crealloc((void **)&data->points, sizeof(struct point), data->num_points, size)) {
			ERRNO_OUT("Unable to grow dataset %d buffer", data->id);
			return -1;
		}

		data->num_points = size;
	} else {
		DEBUG_OUT("Not shrinking dataset %d\n", data->id);
	}

	return 0;
}

// Initializes the dataset's rwlock and data structures so that the dataset
// will show the loading animation, and assigns the dataset the given ID (which
// should be unique).
void vis_init_dataset(struct dataset *data, int id)
{
#ifdef PTHREAD_RWLOCK_WRITER_NONRECURSIVE_INITIALIZER_NP
	data->lock = (pthread_rwlock_t)PTHREAD_RWLOCK_WRITER_NONRECURSIVE_INITIALIZER_NP;
#else
	data->lock = (pthread_rwlock_t)PTHREAD_RWLOCK_INITIALIZER;
#endif

	data->id = id;

	data->parent = NULL;
	data->children = nl_fifo_create();
	data->last_frame = vis_state.draw_frame;

	data->visible = 1;

	// default to global drawing mode
	data->default_mode = DRAW_DEFAULT;
	data->thickness = 3;

	vis_reset_dataset_transform(data);
	vis_reset_dataset(data);
	vis_reset_dataset_clip(data);

	vis_reset_grid(&data->grid);
	vis_reset_axes(&data->axes);
	data->grid.mode = GRID_DEFAULT;
	data->axes.mode = AXES_DEFAULT;
}

static struct vis_mat4 vis_dataset_rot_matrix_unlocked(struct dataset *data)
{
	return vis_mat_xyz_rotation(data->s_xr * M_PI / 180, data->s_yr * M_PI / 180, data->s_zr * M_PI / 180);
}

static struct vis_mat4 vis_dataset_scale_matrix_unlocked(struct dataset *data)
{
	return vis_mat_xyz_scale(data->s_xs, data->s_ys, data->s_zs);
}

static struct vis_mat4 vis_dataset_prerot_matrix_unlocked(struct dataset *data)
{
	return vis_mat_xyz_rotation(data->s_pre_xr * M_PI / 180, data->s_pre_yr * M_PI / 180, data->s_pre_zr * M_PI / 180);
}

// Call this with a dataset lock held
struct vis_mat4 vis_dataset_transform_unlocked(struct dataset *data)
{
	struct vis_mat4 m;

	m = vis_mat_mult(
			vis_mat_xyz_translation(data->s_x, data->s_y, data->s_z),
			vis_dataset_rot_matrix_unlocked(data)
			);
	m = vis_mat_mult(
			m,
			vis_dataset_scale_matrix_unlocked(data)
			);
	m = vis_mat_mult(
			m,
			vis_dataset_prerot_matrix_unlocked(data)
			);

	return m;
}

// Computes the dataset's own transformation matrix from its smoothed separate
// transform values
struct vis_mat4 vis_dataset_transform(struct dataset *data)
{
	struct vis_mat4 m;

	DSET_LOCK_READ(data);

	m = vis_dataset_transform_unlocked(data);

	DSET_UNLOCK(data);

	return m;
}

static void set_dataset_parent_unlocked(struct dataset *data, struct dataset *parent, int lock_self, int lock_parent)
{
	DEBUG_OUT("Changing dataset %d parent from %p to %p\n", data->id, data->parent, parent);
	
	if (lock_self) {
		DSET_LOCK_WRITE(data);
	}

	if (data == parent) {
		ERROR_OUT("Cannot make dataset %d its own parent\n", data->id);
		if (lock_self) {
			DSET_UNLOCK(data);
		}
		return;
	}

	if (data->id <= 0) {
		ERROR_OUT("Cannot change the parent of overlay or default dataset %d.\n", data->id);
		if (lock_self) {
			DSET_UNLOCK(data);
		}
		return;
	}

	// If the dataset already has a parent, remove it first
	if (data->parent) {
		if (lock_parent) {
			DSET_LOCK_WRITE(data->parent);
		}

		if (nl_fifo_remove(data->parent->children, data)) {
			ERROR_OUT("Error removing dataset %d from its parent %d\n",
					data->id, data->parent->id);
		}

		// FIXME: for this approach to smoothing reparenting to work,
		// the entire chain of parents' transformations must be removed
		// and then the new chain of transformations applied.  That
		// basically means implementing a complete matrix
		// transformation system instead of using the legacy GL system,
		// and recomputing the transforms whenever the hierarchy is
		// changed or any element in the chain has its transform
		// changed.
		//
		// Another approach that could work is moving the smoothing
		// after the parent transforms are applied, e.g. either
		// computing translation/scale/rotation from the modelview
		// matrix and smoothing those (which wouldn't handle skew
		// caused by asymmetric scaling followed by rotation followed
		// by scaling etc.), or smoothing the actual modelview matrix
		// coefficients (not sure if this would result in
		// invalid/degenerate/broken intervening matrices).
		//
		// I kind of want to keep using the legacy GL system because
		// it's almost guaranteed to be faster than whatever I could
		// create.
		//
		// TODO: decide whether to get rid of the reparenting
		// smoothing, accept it as broken, make it kind of work for a
		// single parent layer, or move dataset animation after the
		// transform is computed.
		data->s_visible *= data->parent->s_visible;

		// Need to project the dataset's position based on the parent's rotation etc.
		struct vis_mat4 p_xf = vis_dataset_transform_unlocked(data->parent);
		struct vis_vec4 offset = vis_mat_mult_vec(
				p_xf,
				(struct vis_vec4){ .v = { data->s_x, data->s_y, data->s_z, 1 } }
				);
		data->s_x = offset.x;
		data->s_y = offset.y;
		data->s_z = offset.z;

		// Multiply existing rotation by the prerot matrix, then
		// convert to x, y, z. TODO: follow parent chain
		struct vis_mat4 p_prerot = vis_dataset_prerot_matrix_unlocked(data->parent);
		struct vis_mat4 d_rot = vis_dataset_rot_matrix_unlocked(data);
		struct vis_mat4 rot = vis_mat_mult(p_prerot, d_rot);
		struct vis_vec4 rxyz = vis_mat_xyz_from_rotation(rot);
		data->s_xr = rxyz.x * 180.0 / M_PI;
		data->s_yr = rxyz.y * 180.0 / M_PI;
		data->s_zr = rxyz.z * 180.0 / M_PI;

		// FIXME: totally broken
		// Compensate for scale, ignoring the possibility of skew
		// Rotate scaling matrix based on parent dataset's main
		// rotation, then project the scaling vector into the parent's
		// scale (TODO: is this right?)  TODO: follow parent chain
		struct vis_mat4 p_rot = vis_dataset_rot_matrix_unlocked(data->parent);
		/*
		struct vis_mat4 p_s = vis_dataset_scale_matrix_unlocked(data->parent);
		struct vis_mat4 p_rs = vis_mat_mult(p_rot, p_s);
		struct vis_vec4 d_s = vis_mat_mult_vec(p_rs, (struct vis_vec4){ .v = { data->s_xs, data->s_ys, data->s_zs } });
		data->s_xs = d_s.x;
		data->s_ys = d_s.y;
		data->s_zs = d_s.z;
		*/

		// Multiply existing pre-rotation by the rotation matrix, then
		// convert to x, y, z. TODO: follow parent chain
		// FIXME: appears to do nothing
		// TODO: Maybe children should ignore pre-rotation
		// struct vis_mat4 d_prerot = vis_dataset_prerot_matrix_unlocked(data);
		// struct vis_mat4 prerot = vis_mat_mult(p_rot, d_prerot);
		struct vis_vec4 prxyz = vis_mat_xyz_from_rotation(p_rot); // FIXME: this probably needs to compensate for the rotation from above as well
		data->s_pre_xr = prxyz.x * 180.0 / M_PI;
		data->s_pre_yr = prxyz.y * 180.0 / M_PI;
		data->s_pre_zr = prxyz.z * 180.0 / M_PI;

		/*
		// FIXME: the compensating rotation needs to be valid within the new parent
		// FIXME: any existing rotation of the child will invalidate
		// the sequential compensating rotations;
		struct vis_vec4 prerot = vis_vec_reverse_rotation(
				data->parent->s_pre_xr * M_PI / 180,
				data->parent->s_pre_yr * M_PI / 180,
				data->parent->s_pre_zr * M_PI / 180
				);

		data->s_pre_xr -= prerot.x * 180 / M_PI;
		data->s_pre_yr -= prerot.y * 180 / M_PI;
		data->s_pre_zr -= prerot.z * 180 / M_PI;

		// FIXME: scale will be on wrong vectors if there is rotation
		data->s_xs *= data->parent->s_xs;
		data->s_ys *= data->parent->s_ys;
		data->s_zs *= data->parent->s_zs;

		struct vis_vec4 rot = vis_vec_reverse_rotation(
				data->parent->s_xr * M_PI / 180,
				data->parent->s_yr * M_PI / 180,
				data->parent->s_zr * M_PI / 180
				);

		data->s_xr -= rot.x * 180 / M_PI;
		data->s_yr -= rot.y * 180 / M_PI;
		data->s_zr -= rot.z * 180 / M_PI;
		*/

		if (lock_parent) {
			DSET_UNLOCK(data->parent);
		}
	}

	data->parent = parent;
	data->debug_next = 1; // XXX

	if (parent) {
		if (lock_parent) {
			DSET_LOCK_WRITE(parent);
		}

		if (parent->id <= 0) {
			ERROR_OUT("Overlay or default dataset %d cannot be made the parent of dataset %d\n",
					parent->id, data->id);
			data->parent = NULL;
		} else {
			// FIXME: There will be jumps in visibility and scale if moving to a
			// dataset at zero scale or zero visibility
			if (data->parent->s_visible >= 1e-6) {
				data->s_visible /= data->parent->s_visible;
			}

			struct vis_mat4 p_xf = vis_mat_invert(vis_dataset_transform_unlocked(data->parent));
			struct vis_vec4 offset = vis_mat_mult_vec(
					p_xf,
					(struct vis_vec4){ .v = { data->s_x, data->s_y, data->s_z, 1 } }
					);
			data->s_x = offset.x;
			data->s_y = offset.y;
			data->s_z = offset.z;

			// Multiply existing rotation by the prerot matrix, then
			// convert to x, y, z. TODO: follow parent chain
			// FIXME: ignores any existing dataset rotation
			struct vis_mat4 p_prerot = vis_dataset_prerot_matrix_unlocked(data->parent);
			struct vis_mat4 rot = vis_mat_invert(p_prerot);
			struct vis_vec4 rxyz = vis_mat_xyz_from_rotation(rot);
			data->s_xr = rxyz.x * 180.0 / M_PI;
			data->s_yr = rxyz.y * 180.0 / M_PI;
			data->s_zr = rxyz.z * 180.0 / M_PI;


			// TODO: apply forward rotation compensation similar to
			// semi-working reverse rotation compensation above

			/*
			struct vis_vec4 prerot = vis_vec_reverse_rotation(
					data->parent->s_pre_xr * M_PI / 180,
					data->parent->s_pre_yr * M_PI / 180,
					data->parent->s_pre_zr * M_PI / 180
					);

			data->s_pre_xr += prerot.x * 180 / M_PI;
			data->s_pre_yr += prerot.y * 180 / M_PI;
			data->s_pre_zr += prerot.z * 180 / M_PI;

			if (fabs(data->parent->s_xs) >= 1e-6) {
				data->s_xs /= data->parent->s_xs;
			}
			if (fabs(data->parent->s_ys) >= 1e-6) {
				data->s_ys /= data->parent->s_ys;
			}
			if (fabs(data->parent->s_zs) >= 1e-6) {
				data->s_zs /= data->parent->s_zs;
			}

			struct vis_vec4 rot = vis_vec_reverse_rotation(
					data->parent->s_xr * M_PI / 180,
					data->parent->s_yr * M_PI / 180,
					data->parent->s_zr * M_PI / 180
					);

			data->s_xr += rot.x * 180 / M_PI;
			data->s_yr += rot.y * 180 / M_PI;
			data->s_zr += rot.z * 180 / M_PI;
			*/

			nl_fifo_put(parent->children, data);
		}

		if (lock_parent) {
			DSET_UNLOCK(parent);
		}
	}

	if (lock_self) {
		DSET_UNLOCK(data);
	}
}

// Sets a dataset's parent to the given other dataset.  Overlay datasets and
// the default dataset cannot be parents or children.  Doesn't check for cycles
// in the parent/child graph.
void vis_set_dataset_parent(struct dataset *data, struct dataset *parent)
{
	set_dataset_parent_unlocked(data, parent, 1, 1);
}

static void clear_dataset_unlocked(struct dataset *data)
{
	DEBUG_OUT("Clearing dataset %d\n", data->id);

	if (data->labels != NULL) {
		nl_fifo_clear_cb(data->labels, destroy_label_cb, NULL);
	}
	data->num_valid_points = 0;
	data->has_grid = 0;
	data->has_axes = 0;
	data->current_grid = NULL;
	data->current_axes = NULL;
	data->subset_start = 0;
	data->subset_length = -1;
	data->color_mode = COLOR_NORMAL;
	data->depth_func = GL_ALWAYS;
	data->clear_depth = 0;
	data->stipple = 0;

	data->vector_axis = VECTOR_X_AXIS;
	data->vector_offset = -1;
	data->vector_interval = -1;
}

// Removes the dataset's points, subset range, and labels, but does not show
// the loading animation.  Preserves transformation and grid/axes.
void vis_clear_dataset(struct dataset *data)
{
	DSET_LOCK_WRITE(data);

	clear_dataset_unlocked(data);
	realloc_dataset(data, MIN_DATASET_SIZE);

	DSET_UNLOCK(data);
}

// Clears and frees the dataset's buffers and labels, causing the dataset to
// display the loading animation.  Resets the per-point offset and unhides the
// dataset, but does not reset the dataset's grid, transformation, or clipping
// region.
void vis_reset_dataset(struct dataset *data)
{
	DSET_LOCK_WRITE(data);

	data->visible = 1;

	data->idle_speed = 1;

	data->off_incr = 1;
	data->xoff = 0;
	data->yoff = 0;
	data->zoff = 0;

	clear_dataset_unlocked(data);

	free(data->points);
	data->points = NULL;

	nl_fifo_destroy(data->labels);
	data->labels = NULL;

	DSET_UNLOCK(data);
}

// Deallocates any internal data structures and destroys the dataset's lock,
// but does not free the dataset itself.  First obtains a write lock to ensure
// no other thread is using the dataset.
void vis_cleanup_dataset(struct dataset *data)
{
	int ret;

	vis_reset_dataset(data);

	DSET_LOCK_WRITE(data);

	if (data->parent) {
		set_dataset_parent_unlocked(data, NULL, 0, 1);
	}

	if (data->children) {
		struct dataset *child;

		// Reparent any children to the top level
		while((child = nl_fifo_get(data->children)) != NULL) {
			DSET_LOCK_WRITE(child);
			child->parent = NULL;
			DSET_UNLOCK(child);
		}

		nl_fifo_destroy(data->children);
		data->children = NULL;
	}

	DSET_UNLOCK(data);

	ret = pthread_rwlock_destroy(&data->lock);
	if (ret) {
		ERROR_OUT("Error destroying lock on dataset %p: %d (%s)\n", data, ret, strerror(ret));
	}
}

// Frees the given dataset and any associated resources.  Ignores the built-in
// default and overlay datasets.
void vis_free_dataset(struct dataset *data)
{
	if (data->id == 0 || data == &vis_state.overlay || data == &vis_state.new_data) {
		DEBUG_OUT("Not freeing dataset %p with ID %d\n", data, data->id);
		return;
	}

	vis_cleanup_dataset(data);
	free(data);
}

// nl_fifo callback variant of vis_free_dataset()
static void vis_free_dataset_cb(void *data, __attribute__((unused)) void *user_data)
{
	vis_free_dataset(data);
}

// Destroys all datasets except for the default dataset with ID 0.
void vis_clear_datasets(void)
{
	// TODO: this needs a global list lock if going full multithreaded and multi-connection
	nl_fifo_clear_cb(vis_state.datasets, vis_free_dataset_cb, NULL);
	nl_fifo_put(vis_state.datasets, &vis_state.current_data);
}

// Grows the dataset's buffer as needed to accommodate at least increment more
// valid points.  Always grows at least by MIN_DATASET_INCREMENT or
// (size/MIN_DATASET_FACTOR), whichever is larger.
int vis_grow_dataset(struct dataset *data, size_t increment)
{
	ssize_t overage = data->num_valid_points + increment - data->num_points;

	if(overage > 0 || data->points == NULL) {
		overage = MAX_NUM(MIN_DATASET_INCREMENT, overage);
		overage = MAX_NUM((ssize_t)data->num_points / MIN_DATASET_FACTOR, overage);

		return realloc_dataset(data, data->num_points + overage);
	}

	return 0;
}

struct dataset *vis_find_existing_dataset(int id)
{
	if (id == -1) {
		ERROR_OUT("Invalid dataset ID %d\n", id);
		return NULL;
	}

	struct dataset *d;
	const struct nl_fifo_element *marker = NULL;
	while((d = nl_fifo_next(vis_state.datasets, &marker))) {
		if (d->id == id) {
			return d;
		}
	}

	return NULL;
}

struct dataset *vis_find_or_create_dataset(int id)
{
	struct dataset *d;

	d = vis_find_existing_dataset(id);
	if (d != NULL) {
		return d;
	}

	INFO_OUT("Dataset with ID %d not found; creating it\n", id);

	struct dataset *data = calloc(1, sizeof(struct dataset));
	if (data == NULL) {
		ERRNO_OUT("Error allocating memory for a new dataset with ID %d\n", id);
		return NULL;
	}

	int ret = nl_fifo_put(vis_state.datasets, data);
	if (ret <= 0) {
		ERROR_OUT("Error adding a new dataset with ID %d to the list of datasets: %d (%s)\n", id, -ret, strerror(-ret));
		free(data);
		return NULL;
	}

	vis_init_dataset(data, id);

	// This is an overlay dataset, so don't show the loading animation or
	// grids/axes by default.
	if (id < -1) {
		INFO_OUT("Dataset with ID %d is an overlay; clearing it after creation\n", id);
		vis_clear_dataset(data);
		vis_set_dataset_axes(data, &(struct axes){.mode = AXES_NONE});
		vis_set_dataset_grid(data, &(struct grid){.mode = GRID_NONE}, 1);
	}

	return data;
}

// Creates a copy of the given label and its text string.  The copy and its
// text must be freed by vis_free_label or by adding them to a dataset.
static struct label *copy_label(struct label *label)
{
	struct label *new_label = malloc(sizeof(struct label));
	if (new_label == NULL) {
		ERRNO_OUT("Error allocating space to copy a label");
		return NULL;
	}

	memcpy(new_label, label, sizeof(struct label));

	new_label->text = strdup(label->text);
	if (new_label->text == NULL) {
		ERRNO_OUT("Error allocating space to copy a label's text");
		free(new_label);
		return NULL;
	}

	return new_label;
}

// Adds the given label to the dataset's list of labels.  This transfers
// ownership of the label and its allocated text string to the dataset, so pass
// in a label structure and text string that can be freed by free(), by the
// dataset.
void vis_add_label(struct dataset *data, struct label *label)
{
	if (CHECK_NULL(data) || CHECK_NULL(label)) {
		return;
	}

	if (setup_labels(data)) {
		return;
	}

	if (nl_fifo_put(data->labels, label) <= 0) {
		ERROR_OUT("Error adding a new label to the list of labels on dataset %p\n", data);
	}
}

// Copies points and labels from the source dataset to the destination dataset.
// Obtains a read lock on src and a write lock on dest.
//
// This is useful e.g. in preparation for an "in-place" (not really in-place
// because of the copy) dataset modification command.
void vis_copy_dataset(struct dataset *src, struct dataset *dest)
{
	DSET_LOCK_READ_WRITE(src, dest);

	size_t new_count = MAX_NUM(src->num_points, dest->num_points);

	if (realloc_dataset(dest, new_count)) {
		ERROR_OUT("Error (re)allocating datapoints buffer for copy on dataset %d\n", dest->id);
		free(dest->points);
		dest->points = NULL;
		dest->num_points = 0;
		dest->num_valid_points = 0;
	} else {
		dest->num_points = new_count;
		if (src->points != NULL) {
			memcpy(dest->points, src->points, sizeof(struct point) * src->num_valid_points);
			dest->num_valid_points = src->num_valid_points;
		} else {
			dest->num_valid_points = 0;
		}
	}

	if (dest->labels != NULL) {
		nl_fifo_clear_cb(dest->labels, destroy_label_cb, NULL);
	}

	struct label *l;
	const struct nl_fifo_element *marker = NULL;
	if(src->labels != NULL) {
		if (setup_labels(dest)) {
			ERROR_OUT("Error setting up labels on dataset %d for copying\n", dest->id);
		} else {
			while((l = nl_fifo_next(src->labels, &marker))) {
				if (nl_fifo_put(dest->labels, copy_label(l)) < 0) {
					ERROR_OUT("Error copying a label from dataset %d to dataset %d\n", src->id, dest->id);
				}
			}
		}
	}

	DSET_UNLOCK_UNLOCK(src, dest);
}

// Called by the *push* functions below to push points from src to dest.
static void vis_push_points_unlocked(struct dataset *src, struct dataset *dest)
{
	size_t new_count = MAX_NUM(src->num_points, dest->num_points);
	size_t old_count = dest->num_points;
	struct point *old_points = dest->points;

	dest->points = src->points;
	dest->num_points = src->num_points;
	dest->num_valid_points = src->num_valid_points;
	dest->has_grid = src->has_grid;
	dest->has_axes = src->has_axes;
	dest->current_grid = NULL;
	dest->current_axes = NULL;
	dest->subset_start = src->subset_start;
	dest->subset_length = src->subset_length;

	src->points = old_points;
	src->num_points = old_count;
	src->num_valid_points = 0;
	src->has_grid = 0;
	src->has_axes = 0;
	src->current_grid = NULL;
	src->current_axes = NULL;
	src->subset_start = 0;
	src->subset_length = -1;

	if (realloc_dataset(src, new_count)) {
		ERROR_OUT("Error (re)allocating datapoints buffer on dataset %d for swapping\n", src->id);
		free(src->points);
		src->points = NULL;
		src->num_points = 0;
		src->num_valid_points = 0;
	}

	// Ensure push always clears the loading animation
	if (dest->points == NULL && realloc_dataset(dest, new_count)) {
		ERROR_OUT("Error allocating datapoints buffer on destination dataset %d after swapping\n", dest->id);
		dest->num_points = 0;
		dest->num_valid_points = 0;
	}
}

// Called by the *push* functions below to push labels from src to dest.
static void vis_push_labels_unlocked(struct dataset *src, struct dataset *dest)
{
	struct nl_fifo *old_labels = dest->labels;
	dest->labels = src->labels;
	src->labels = old_labels;

	if (src->labels != NULL) {
		nl_fifo_clear_cb(src->labels, destroy_label_cb, NULL);
	} else {
		setup_labels(src);
	}

}

// Swaps the contents of the two datasets, grows the now-swapped src dataset to
// be at least as large as its former contents, and clears the new src dataset
// (sets its valid point count to zero).  If there is an error allocating
// memory, the new src dataset will be freed, allowing a future call to grow
// the dataset to try allocating again.
//
// Only data, subset range, and labels are pushed.  Transformation and clipping
// region are left untouched.
void vis_push_dataset(struct dataset *src, struct dataset *dest)
{
	DSET_LOCK_WRITE_WRITE(src, dest);

	vis_push_points_unlocked(src, dest);
	vis_push_labels_unlocked(src, dest);

	DSET_UNLOCK_UNLOCK(src, dest);
}

// Removes dest's existing points (while preserving labels), pushes points from
// src to dest, then removes src's points (while preserving labels).
void vis_push_dataset_points(struct dataset *src, struct dataset *dest)
{
	DSET_LOCK_WRITE_WRITE(src, dest);
	vis_push_points_unlocked(src, dest);
	DSET_UNLOCK_UNLOCK(src, dest);
}

// Removes dest's existing labels, pushes labels from src to dest, then removes src's labels.
void vis_push_dataset_labels(struct dataset *src, struct dataset *dest)
{
	DSET_LOCK_WRITE_WRITE(src, dest);
	vis_push_labels_unlocked(src, dest);
	DSET_UNLOCK_UNLOCK(src, dest);
}

// Prepends or appends src's labels to dest, removing the same number of labels
// from the end if shift is nonzero.
void vis_concat_dataset_labels(struct dataset *src, struct dataset *dest, int prepend, int shift)
{
	DSET_LOCK_WRITE_WRITE(src, dest);

	if (setup_labels(src) || setup_labels(dest)) {
		return;
	}

	if (prepend) {
		if (shift) {
			nl_fifo_remove_end(dest->labels, src->labels->count, destroy_label_cb, NULL);
		}

		nl_fifo_concat_start(src->labels, dest->labels);
	} else {
		if (shift) {
			nl_fifo_remove_start(dest->labels, src->labels->count, destroy_label_cb, NULL);
		}

		nl_fifo_concat_end(src->labels, dest->labels);
	}

	DSET_UNLOCK_UNLOCK(src, dest);
}

// Sets the dataset spacing parameters.  Every incr points, xyz will be added
// to the coordinates.  This is useful for plotting time series that will be
// modified by appending/prepending, so the X coordinates don't have to be
// rewritten.
void vis_set_dataset_offset(struct dataset *data, int incr, float x, float y, float z)
{
	DSET_LOCK_WRITE(data);

	data->off_incr = MAX_NUM(1, incr); // used as a divisor
	data->xoff = x;
	data->yoff = y;
	data->zoff = z;

	DSET_UNLOCK(data);
}

static int vis_dataset_subset_enabled_unlocked(struct dataset *data)
{
	return data->subset_start != 0 || data->subset_length >= 0;
}

// Returns 1 if the dataset has subsetting enabled.  Returns 0 otherwise.
int vis_dataset_subset_enabled(struct dataset *data)
{
	int ret;

	DSET_LOCK_READ(data);

	ret = vis_dataset_subset_enabled_unlocked(data);

	DSET_UNLOCK(data);

	return ret;
}

// Sets a data subset range to display.  Pass 0 for start and -1 for length to
// disable subsetting.  Pass -1 for length and nonzero for start to use the
// remainder of the point set after start.
//
// Per-point offsets start at the start of the subset, allowing scrolling
// through a large dataset.
void vis_set_dataset_subset(struct dataset *data, ssize_t start, ssize_t length)
{
	DSET_LOCK_WRITE(data);

	// Upper-bound clamping happens during drawing
	data->subset_start = start;
	data->subset_length = MAX_NUM(-1, length);

	DSET_UNLOCK(data);
}

// Adds increment to the subset start of every dataset that has subsetting
// enabled.
void vis_scroll_dataset_subsets(ssize_t increment)
{
	struct dataset *d;
	const struct nl_fifo_element *marker = NULL;
	while((d = nl_fifo_next(vis_state.datasets, &marker))) {
		DSET_LOCK_WRITE(d);
		if (vis_dataset_subset_enabled_unlocked(d)) {
			d->subset_start += increment;
		}
		DSET_UNLOCK(d);
	}
}

// Sets an axis, spacing, and offset for "vectors", which are sticks drawn from
// an axis to every interval datapoints within the current subset, starting at
// offset within the subset.  Negative values for either offset or interval, or
// an interval of zero, will disable vector drawing.  A value for thickness
// less than 1.0 will cause the dataset's own line thickness to be used.
void vis_set_dataset_vectors(struct dataset *data, enum vector_axis axis, ssize_t offset, ssize_t interval, float thickness)
{
	DSET_LOCK_WRITE(data);

	data->vector_axis = axis;
	data->vector_offset = offset;
	data->vector_interval = interval;
	data->vector_thickness = thickness;

	DSET_UNLOCK(data);
}

void vis_set_dataset_grid(struct dataset *data, struct grid *grid, int preserve_color)
{
	DSET_LOCK_WRITE(data);

	float r = data->grid.r;
	float g = data->grid.g;
	float b = data->grid.b;

	data->grid = *grid;

	// Preserve existing grid color
	if (preserve_color) {
		data->grid.r = r;
		data->grid.g = g;
		data->grid.b = b;
	}

	// Prevent OpenGL errors due to invalid line size
	if (data->grid.line_size < 1) {
		data->grid.line_size = 1;
	}

	DSET_UNLOCK(data);
}

void vis_set_dataset_grid_color(struct dataset *data, float r, float g, float b, float a)
{
	DSET_LOCK_WRITE(data);

	data->grid.r = r;
	data->grid.g = g;
	data->grid.b = b;

	if (isfinite(a)) {
		data->grid.alpha = a;
	}

	DSET_UNLOCK(data);
}

void vis_set_dataset_axes(struct dataset *data, struct axes *axes)
{
	DSET_LOCK_WRITE(data);
	data->axes = *axes;
	DSET_UNLOCK(data);
}

// Skips all ongoing smoothing animations (s_* variables on struct dataset).
void vis_jump_dataset(struct dataset *data)
{
	DSET_LOCK_WRITE(data);

	data->s_visible = data->visible;

	data->s_x = data->x;
	data->s_y = data->y;
	data->s_z = data->z;

	data->s_pre_xr = data->pre_xrot;
	data->s_pre_yr = data->pre_yrot;
	data->s_pre_zr = data->pre_zrot;

	data->s_xs = data->xscale;
	data->s_ys = data->yscale;
	data->s_zs = data->zscale;

	data->s_xr = data->xrot;
	data->s_yr = data->yrot;
	data->s_zr = data->zrot;

	DSET_UNLOCK(data);
}

void vis_move_dataset(struct dataset *data, int relative, float x, float y, float z)
{
	DSET_LOCK_WRITE(data);

	if (relative) {
		x += data->x;
		y += data->y;
		z -= data->z; // stored with the opposite sign; see below
	}

	data->x = x;
	data->y = y;
	data->z = -z;

	DSET_UNLOCK(data);
}

void vis_scale_dataset(struct dataset *data, int relative, float xs, float ys, float zs)
{
	DSET_LOCK_WRITE(data);

	if (relative) {
		xs *= data->xscale;
		ys *= data->yscale;
		zs *= data->zscale;
	}

	data->xscale = xs;
	data->yscale = ys;
	data->zscale = zs;

	DSET_UNLOCK(data);
}

void vis_rotate_dataset(struct dataset *data, int relative, int immediate, float xr, float yr, float zr)
{
	DSET_LOCK_WRITE(data);

	if (relative) {
		xr += data->xrot;
		yr += data->yrot;
		zr += data->zrot;
	}

	xr = vis_clamp_angle(xr, NULL);
	yr = vis_clamp_angle(yr, NULL);
	zr = vis_clamp_angle(zr, NULL);

	data->xrot = xr;
	data->yrot = yr;
	data->zrot = zr;

	if (immediate) {
		data->s_xr = xr;
		data->s_yr = yr;
		data->s_zr = zr;
	}

	DSET_UNLOCK(data);
}

void vis_pre_rotate_dataset(struct dataset *data, int immediate, float xr, float yr, float zr)
{
	DSET_LOCK_WRITE(data);

	xr = vis_clamp_angle(xr, NULL);
	yr = vis_clamp_angle(yr, NULL);
	zr = vis_clamp_angle(zr, NULL);

	data->pre_xrot = xr;
	data->pre_yrot = yr;
	data->pre_zrot = zr;

	if (immediate) {
		data->s_pre_xr = xr;
		data->s_pre_yr = yr;
		data->s_pre_zr = zr;
	}

	DSET_UNLOCK(data);
}

// Moves the dataset back to the world origin with no rotation and 1:1 scale.
// Does not clear the dataset's clipping parameters.
void vis_reset_dataset_transform(struct dataset *data)
{
	DSET_LOCK_WRITE(data);

	data->x = 0;
	data->y = 0;
	data->z = 0;
	data->xscale = 1;
	data->yscale = 1;
	data->zscale = 1;
	data->xrot = 0;
	data->yrot = 0;
	data->zrot = 0;
	data->pre_xrot = 0;
	data->pre_yrot = 0;
	data->pre_zrot = 0;

	DSET_UNLOCK(data);
}

// TODO: Cleaner way of unrotating labels?
// FIXME: this can't undo degenerate scaling/rotation
// FIXME: scaling distorts pre-rotation, so labels get heavily skewed
// Call while dataset is locked
void vis_unapply_dataset_scalerot(struct dataset *data, int scale, int rot)
{
	if (rot) {
		glRotatef(-data->s_pre_zr, 0, 0, 1);
		glRotatef(-data->s_pre_yr, 0, 1, 0);
		glRotatef(-data->s_pre_xr, 1, 0, 0);
	}

	if (scale) {
		float xs = data->s_xs;
		float ys = data->s_ys;
		float zs = data->s_zs;

		if (fabs(xs) < 0.00001) {
			xs = 1;
		}

		if (fabs(ys) < 0.00001) {
			ys = 1;
		}

		if (fabs(zs) < 0.00001) {
			zs = 1;
		}

		glScalef(1.0 / xs, 1.0 / ys, 1.0 / zs);
	}

	if (rot) {
		glRotatef(-data->s_zr, 0, 0, 1);
		glRotatef(-data->s_yr, 0, 1, 0);
		glRotatef(-data->s_xr, 1, 0, 0);
	}
}

// Clears the dataset's clipping region, so there is no volumetric clipping.
void vis_reset_dataset_clip(struct dataset *data)
{
	DSET_LOCK_WRITE(data);

	memset(&data->clip, 0, sizeof(struct clip));

	DSET_UNLOCK(data);
}

// Sets the dataset's clipping region to the given clip parameters.
void vis_set_dataset_clip(struct dataset *data, struct clip *clip)
{
	DSET_LOCK_WRITE(data);

	data->clip = *clip;

	DSET_UNLOCK(data);
}

void vis_set_dataset_visible(struct dataset *data, float visible)
{
	DSET_LOCK_WRITE(data);
	data->visible = visible;
	DSET_UNLOCK(data);
}

void vis_set_dataset_idle_speed(struct dataset *data, float speed)
{
	DSET_LOCK_WRITE(data);
	data->idle_speed = speed;
	DSET_UNLOCK(data);
}

void vis_set_dataset_draw_mode(struct dataset *data, enum draw_mode mode)
{
	DSET_LOCK_WRITE(data);
	data->default_mode = mode;
	DSET_UNLOCK(data);
}

void vis_set_dataset_thickness(struct dataset *data, float thickness)
{
	DSET_LOCK_WRITE(data);
	data->thickness = MAX_NUM(0.1, thickness);
	DSET_UNLOCK(data);
}

void vis_set_dataset_color_mode(struct dataset *data, enum color_mode mode)
{
	DSET_LOCK_WRITE(data);
	data->color_mode = mode;
	DSET_UNLOCK(data);
}

void vis_set_dataset_depth_func(struct dataset *data, GLenum depth_func, unsigned int clear)
{
	DSET_LOCK_WRITE(data);
	data->depth_func = depth_func;
	data->clear_depth = !!clear;
	DSET_UNLOCK(data);
}

void vis_set_dataset_stipple(struct dataset *data, int enabled)
{
	DSET_LOCK_WRITE(data);
	data->stipple = !!enabled;
	DSET_UNLOCK(data);
}

// Adds the source dataset to the end of the destination dataset
static int append_dataset_unlocked(struct dataset *src, struct dataset *dest)
{
	if (vis_grow_dataset(dest, src->num_valid_points)) {
		ERROR_OUT("Error growing destination dataset %d when appending from dataset %d\n", dest->id, src->id);
		return -1;
	}

	memcpy(dest->points + dest->num_valid_points, src->points, sizeof(struct point) * src->num_valid_points);

	dest->num_valid_points += src->num_valid_points;

	return 0;
}

static int prepend_dataset_unlocked(struct dataset *src, struct dataset *dest)
{
	if (vis_grow_dataset(dest, src->num_valid_points)) {
		ERROR_OUT("Error growing destination dataset %d when prepending from dataset %d\n", dest->id, src->id);
		return -1;
	}

	memmove(dest->points + src->num_valid_points, dest->points, sizeof(struct point) * dest->num_valid_points);
	memcpy(dest->points, src->points, sizeof(struct point) * src->num_valid_points);

	dest->num_valid_points += src->num_valid_points;

	return 0;
}

static void remove_from_start_unlocked(struct dataset *dest, size_t count)
{
	if (count >= dest->num_valid_points) {
		// Everything would be removed; skip the memmove
		dest->num_valid_points = 0;
		return;
	}

	memmove(dest->points, dest->points + count, sizeof(struct point) * (dest->num_valid_points - count));

	dest->num_valid_points -= count;
}

static void remove_from_end_unlocked(struct dataset *dest, size_t count)
{
	if (count >= dest->num_valid_points) {
		dest->num_valid_points = 0;
		return;
	}

	dest->num_valid_points -= count;
}

void vis_dataset_remove_start(struct dataset *data, size_t count)
{
	DSET_LOCK_WRITE(data);
	remove_from_start_unlocked(data, count);
	DSET_UNLOCK(data);
}

void vis_dataset_remove_end(struct dataset *data, size_t count)
{
	DSET_LOCK_WRITE(data);
	remove_from_end_unlocked(data, count);
	DSET_UNLOCK(data);
}

// Appends all of the points in src to the end of dest, then clears src.  Does
// not append or remove any labels in dest, but does clear any labels in src.
void vis_append_dataset(struct dataset *src, struct dataset *dest)
{
	DSET_LOCK_WRITE_WRITE(src, dest);

	append_dataset_unlocked(src, dest);

	clear_dataset_unlocked(src);

	DSET_UNLOCK_UNLOCK(src, dest);
}

// Removes the leading src->num_valid_points points from dest, appends all of
// src's points to dest, then clears src.
void vis_append_shift_dataset(struct dataset *src, struct dataset *dest)
{
	DSET_LOCK_WRITE_WRITE(src, dest);

	remove_from_start_unlocked(dest, src->num_valid_points);
	append_dataset_unlocked(src, dest);
	clear_dataset_unlocked(src);

	DSET_UNLOCK_UNLOCK(src, dest);
}

// Inserts all of src's points before the beginning of dest's points, then
// clears src.  Does not add or remove any labels in dest.
void vis_prepend_dataset(struct dataset *src, struct dataset *dest)
{
	DSET_LOCK_WRITE_WRITE(src, dest);

	prepend_dataset_unlocked(src, dest);

	clear_dataset_unlocked(src);

	DSET_UNLOCK_UNLOCK(src, dest);
}

// Removes the trailing src->num_valid_points points from dest, inserts src's
// points before dest's, then clears src.
void vis_prepend_shift_dataset(struct dataset *src, struct dataset *dest)
{
	DSET_LOCK_WRITE_WRITE(src, dest);

	remove_from_end_unlocked(dest, src->num_valid_points);
	prepend_dataset_unlocked(src, dest);
	clear_dataset_unlocked(src);

	DSET_UNLOCK_UNLOCK(src, dest);
}

// Prints debugging information about the dataset
// Set show_modelview to 1 if the current modelview matrix is the dataset's
// modelview matrix
void vis_debug_dataset(struct dataset *data, int forced, int show_modelview)
{
#ifdef DEBUG
	const int debug = 1;
#else
	const int debug = 0;
#endif

	if (debug || forced || data->debug_next) {
		INFO_OUT("There are %u datasets\n", vis_state.datasets->count);
		INFO_OUT("\e[1;33mScratch dataset:\e[0m\n\t\e[36m%zu valid points, %zu point buffer size, %u labels\n"
				"points buffer: \e[1m%p\e[22m, labels list: \e[1m%p\e[22m\n"
				"\tsubset start at \e[1m%zd\e[22m, length \e[1m%zd\e[22m\n"
				"\toffincr=%d xoff=\e[1m%.3f\e[22m yoff=\e[1m%.3f\e[22m zoff=\e[1m%.3f\e[22m\n"
				"\tx=\e[1m%.3f\e[22m y=\e[1m%.3f\e[22m z=\e[1m%.3f\e[22m\n"
				"\txs=\e[1m%.3f\e[22m ys=\e[1m%.3f\e[22m zs=\e[1m%.3f\e[22m\n"
				"\txr=\e[1m%.3f\e[22m yr=\e[1m%.3f\e[22m zr=\e[1m%.3f\e[0m\n",
				vis_state.new_data.num_valid_points, vis_state.new_data.num_points,
				vis_state.new_data.labels ? vis_state.new_data.labels->count : 0,
				vis_state.new_data.points, vis_state.new_data.labels,
				vis_state.new_data.subset_start, vis_state.new_data.subset_length,
				vis_state.new_data.off_incr, vis_state.new_data.xoff, vis_state.new_data.yoff, vis_state.new_data.zoff,
				vis_state.new_data.x, vis_state.new_data.y, vis_state.new_data.z,
				vis_state.new_data.xscale, vis_state.new_data.yscale, vis_state.new_data.zscale,
				vis_state.new_data.xrot, vis_state.new_data.yrot, vis_state.new_data.zrot
			);

		char dset_parent[32] = "[none]";
		if (data->parent) {
			snprintf(dset_parent, 32, "%d", data->parent->id);
		}

		INFO_OUT("\e[1;%dmDataset %d:\e[0m\n\t\e[1;36m%zu\e[22m valid points, \e[1m%zu\e[22m point buffer size, \e[1m%u\e[22m labels\n"
				"\t%d points buffer: \e[1m%p\e[22m, labels list: \e[1m%p\e[22m\n"
				"\t%d subset start at \e[1m%zd\e[22m, length \e[1m%zd\e[22m\n"
				"\t%d offincr=\e[1m%d\e[22m xoff=\e[1m%.3f\e[22m yoff=\e[1m%.3f\e[22m zoff=\e[1m%.3f\e[22m\n"
				"\t%d draw_mode=\e[1m%d\e[22m\n"
				"\t%d visibility=\e[1m%.2f\e[22m s_vis=\e[1m%.2f\e[22m\n"
				"\t%d x=\e[1m%.3f\e[22m y=\e[1m%.3f\e[22m z=\e[1m%.3f\e[22m\n"
				"\t%d pre_xr=\e[1m%.3f\e[22m pre_yr=\e[1m%.3f\e[22m pre_zr=\e[1m%.3f\e[22m\n"
				"\t%d xs=\e[1m%.3f\e[22m ys=\e[1m%.3f\e[22m zs=\e[1m%.3f\e[22m\n"
				"\t%d xr=\e[1m%.3f\e[22m yr=\e[1m%.3f\e[22m zr=\e[1m%.3f\e[22m\n"
				"\t%d x_sm=\e[1m%.3f\e[22m y_sm=\e[1m%.3f\e[22m z_sm=\e[1m%.3f\e[22m\n"
				"\t%d pre_xr_sm=\e[1m%.3f\e[22m pre_yr_sm=\e[1m%.3f\e[22m pre_zr_sm=\e[1m%.3f\e[22m\n"
				"\t%d xs_sm=\e[1m%.3f\e[22m ys_sm=\e[1m%.3f\e[22m zs_sm=\e[1m%.3f\e[22m\n"
				"\t%d xr_sm=\e[1m%.3f\e[22m yr_sm=\e[1m%.3f\e[22m zr_sm=\e[1m%.3f\e[22m\n"
				"\t%d visible=\e[1m%.3f\e[22m idle_speed=\e[1m%.3f\e[22m\n"
				"\t%d Clip:\n"
				"\t%d \thave_xmin=\e[1m%d\e[22m have_xmax=\e[1m%d\e[22m\n"
				"\t%d \thave_ymin=\e[1m%d\e[22m have_ymax=\e[1m%d\e[22m\n"
				"\t%d \thave_zmin=\e[1m%d\e[22m have_zmax=\e[1m%d\e[22m\n"
				"\t%d \tclip_labels=\e[1m%u\e[22m\n"
				"\t%d \txmin=\e[1m%f\e[22m xmax=\e[1m%f\e[22m\n"
				"\t%d \tymin=\e[1m%f\e[22m ymax=\e[1m%f\e[22m\n"
				"\t%d \tzmin=\e[1m%f\e[22m zmax=\e[1m%f\e[22m\n"
				"\t\e[35m%d Parent:\n"
				"\t%d \tid=\e[1m%s\e[0m\n",
				data->id % 6 + 31, data->id, data->num_valid_points, data->num_points,
				data->labels ? data->labels->count : 0,
				data->id, data->points, data->labels,
				data->id, data->subset_start, data->subset_length,
				data->id, data->off_incr, data->xoff, data->yoff, data->zoff,
				data->id, data->default_mode,
				data->id, data->visible, data->s_visible,
				data->id, data->x, data->y, data->z,
				data->id, data->pre_xrot, data->pre_yrot, data->pre_zrot,
				data->id, data->xscale, data->yscale, data->zscale,
				data->id, data->xrot, data->yrot, data->zrot,
				data->id, data->s_x, data->s_y, data->s_z,
				data->id, data->s_pre_xr, data->s_pre_yr, data->s_pre_zr,
				data->id, data->s_xs, data->s_ys, data->s_zs,
				data->id, data->s_xr, data->s_yr, data->s_zr,
				data->id, data->visible, data->idle_speed,
				data->id,
				data->id, data->clip.have_xmin, data->clip.have_xmax,
				data->id, data->clip.have_ymin, data->clip.have_ymax,
				data->id, data->clip.have_zmin, data->clip.have_zmax,
				data->id, data->clip.clip_labels,
				data->id, data->clip.xmin, data->clip.xmax,
				data->id, data->clip.ymin, data->clip.ymax,
				data->id, data->clip.zmin, data->clip.zmax,
				data->id,
				data->id, dset_parent
			);

		for(size_t i = 0; i < data->num_valid_points && i < 5; i++) {
			struct point *p = &data->points[i];
			switch(p->point_type) {
				case POINT_DATA:
					INFO_OUT("Point %zu: x=%f y=%f z=%f r=%f g=%f b=%f a=%f d=%d\n",
							i, p->p.x, p->p.y, p->p.z,
							p->p.r, p->p.g, p->p.b, p->p.a,
							p->p.disconnect
						);
					break;

				case POINT_BREAK:
					INFO_OUT("Point %zu: break: mode=%d, thickness=%f\n",
							i, p->b.mode, p->b.thickness);
					break;

				case POINT_GRID:
					INFO_OUT("Point %zu: grid\n", i);
					break;

				case POINT_AXES:
					INFO_OUT("Point %zu: axes\n", i);
					break;
			}
		}

		if (show_modelview) {
			struct vis_mat4 mv;
			glGetFloatv(GL_MODELVIEW_MATRIX, mv.v);
			INFO_OUT("\e[1;38;5;24mDataset %d modelview matrix:\e[22m\n", data->id);
			vis_mat_print(stderr, mv);
			fprintf(stderr, "\e[0m");
		}

		INFO_OUT("\e[1;38;5;26mDataset %d computed matrix:\e[22m\n", data->id);
		vis_mat_print(stderr, vis_dataset_transform_unlocked(data));
		fprintf(stderr, "\e[0m");

		data->debug_next = 0;
	}
}

static void draw_idle_animation(struct dataset *data, float base_alpha)
{
	float adjusted_frame = data->idle_speed * vis_state.frame * 60.0 / (gl_win.refresh > 0 ? gl_win.refresh : 60.0) + 45.0 * abs(data->id);

	// Subset start and end, *inclusive*
	ssize_t start_point = 0;
	ssize_t end_point = 360;

	if (data->subset_start >= 0) {
		start_point = MIN_NUM(data->subset_start, 360);
	}

	if (data->subset_length >= 0) {
		end_point = MIN_NUM((ssize_t)360, start_point + data->subset_length);
	}

	for(int i = start_point; i <= end_point; i++) {
		float offi = wrap_float((adjusted_frame / 5.0 + i), 360.0);
		float r = (cosf(adjusted_frame + offi * 11 * M_PI / 180) * 0.1 + 0.8) * CLAMP(0, 1, fabs(120 - offi) / 120.0);
		float g = (cosf(adjusted_frame * -0.7 + offi * 7 * M_PI / 180 + 1) * 0.07 + 0.9) * CLAMP(0, 1, fabs(240 - offi) / 120.0);
		float b = (sinf(adjusted_frame * 0.3 + offi * 13 * M_PI / 180) * 0.09 + 0.85) * CLAMP(0, 1, fabs(360 - offi) / 120.0);

		htColor(r, g, b, 0.7 * base_alpha * data->s_visible);
		glVertex3f(
				0.7 * random_float(0.999, 1.001) * cosf(i * M_PI / 180.0) * (0.7 + 0.5 * cosf((-offi * 2 + fmod(adjusted_frame * 3, 360)) * M_PI / 180.0)),
				0.7 * random_float(0.999, 1.001) * sinf(i * M_PI / 180.0) * (0.7 + 0.5 * sinf((-offi * 3 + fmod(adjusted_frame * 2, 360)) * M_PI / 180.0)),
				0.2 + 0.2 * cosf((offi + fmod(adjusted_frame, 360)) * M_PI / 36.0)
			  );
	}
}

// Enables depth testing and switches the function and mask based on the
// dataset's configured depth function and visibility level.
static void set_depth_mode(struct dataset *data)
{
	glEnable(GL_DEPTH_TEST);

	// Poorly compensate for alpha trickery and lack of depth sorting when fading out
	if (data->visible > 0 || data->s_visible > 0.03) {
		glDepthFunc(data->depth_func);
		glDepthMask(GL_TRUE);
	} else {
		glDepthFunc(GL_ALWAYS);
		glDepthMask(GL_FALSE);
	}
}

// Switches the active drawing mode (unless mode is DRAW_CURRENT), restores
// default blend, depth, and line/point size settings, and calls glBegin().
// Calls glEnd() first if gl_end is nonzero.  Pass negative for thickness (e.g.
// used from a breakpoint) to use the dataset's default thickness.
static void set_draw_mode(struct dataset *data, enum draw_mode mode, float thickness, int gl_end)
{
	if (gl_end) {
		glEnd();
	}

	switch(mode) {
		case DRAW_DEFAULT:
			if (data->default_mode <= DRAW_DEFAULT) {
				vis_state.active_mode = vis_state.default_mode;
			} else {
				vis_state.active_mode = data->default_mode;
			}
			break;

		case DRAW_CURRENT:
			break;

		default:
			vis_state.active_mode = mode;
			break;
	}

	set_depth_mode(data);

	if (data->color_mode & COLOR_ALPHA) {
		glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
	} else {
		glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ONE, GL_ONE);
	}

	int psize, lsize;
	if (thickness >= 0.0) {
		// Thickness from a breakpoint
		psize = thickness + 2;
		lsize = thickness;
	} else {
		// Thickness from the dataset
		psize = data->thickness + 2;
		lsize = data->thickness;
	}

	glPointSize(MAX(0.1, psize));
	glLineWidth(MAX(0.1, lsize));

	glEnable(GL_ALPHA_TEST);
	glAlphaFunc(GL_GEQUAL, 1.0 / 256.0);

	glBegin(vis_state.active_mode);
}

// Returns a hue from 0.0 to 1.0 for COLOR_HUE color mode
// Copied from fft_experiment/lib/plot/glhtui.rb in freq_hue()
static float hue_value(size_t index, size_t length)
{
	float hz_per_bin = 24000.0 / length;
	float hz = MAX_NUM(1, index * hz_per_bin);
	float octave = log2f(hz) - 4; // Octave 0 starts at 16Hz
	float hue = octave / 13.0;

	return CLAMP(0.0, 1.0, hue);
}

// Multiplies the base color by a hue derived from the given dataset or subset index and length.
// For COLOR_HUE.
static void apply_hue_color(size_t index, size_t length, float *r_base, float *g_base, float *b_base)
{
	float r = 1, g = 1, b = 1;
	float hue = hue_value(length - index, length);
	hsv_to_rgb(hue, 0.9, 0.9, &r, &g, &b);

	*r_base *= r;
	*g_base *= g;
	*b_base *= b;
}

// Multiplies the base alpha by a fading value from 0 to 1 (index/length).
static void apply_fade(size_t index, size_t length, float *a_base)
{
	float mult = (float)index/(float)(length - 1);
	*a_base *= mult * mult;
}

// FIXME: Accumulate vectors and draw them at the very end so they work with all drawing modes
// TODO: Draw vectors on the idle/loading animation
static void draw_vector(struct dataset *data, struct point *point, float xoff, float yoff, float zoff)
{
	glEnd();

	if(data->vector_thickness >= 1.0) {
		glLineWidth(data->vector_thickness);
	}

	glBegin(GL_LINES);

	float x = point->p.x + xoff;
	float y = point->p.y + yoff;
	float z = point->p.z + zoff;

	glVertex3f(x, y, z);

	switch(data->vector_axis) {
		case VECTOR_X_AXIS:
			glVertex3f(x, 0, 0);
			break;

		case VECTOR_Y_AXIS:
			glVertex3f(0, y, 0);
			break;

		case VECTOR_Z_AXIS:
			glVertex3f(0, 0, z);
			break;
	}

	// No way to go back and restore prior state for e.g. TRIANGLE_STRIP or QUADS
	set_draw_mode(data, DRAW_CURRENT, -1, 1);

	glVertex3f(x, y, z);
}

static void draw_points(struct dataset *data, float base_alpha)
{
	float xoff = 0, yoff = 0, zoff = 0;
	int off_incr = 0;

	float r, g, b, a;

	ssize_t i;

	// Subset start and end, *inclusive*
	ssize_t start_point = 0;
	ssize_t end_point = data->num_valid_points - 1;

	// TODO: use a separate flag for enabling subsets to allow indefinite
	// subsets (-1 length) that start before 0
	if (vis_dataset_subset_enabled_unlocked(data)) {
		DEBUG_OUT("Using subset drawing\n");
		start_point = MIN_NUM(data->subset_start, (ssize_t)data->num_valid_points - 1);

		if (data->subset_length >= 0) {
			end_point = MIN_NUM((ssize_t)data->num_valid_points - 1, start_point + data->subset_length - 1);
		}
	}

	size_t length = end_point - start_point + 1;
	size_t subset_index = 0;

	// Handle negative starting points by pre-computing offsets to shift
	// everything as if there were blank points before 0
	// TODO: for drawing audio waveforms, it might make more sense to
	// repeat the first point or allow specifying a default.
	if (start_point < 0) {
		subset_index = -start_point;
		start_point = 0;

		if ((ssize_t)subset_index >= data->off_incr) {
			int count = subset_index / data->off_incr;
			int remainder = subset_index - count * data->off_incr;

			xoff += data->xoff * count;
			yoff += data->yoff * count;
			zoff += data->zoff * count;
			off_incr = remainder;
		} else {
			off_incr = subset_index;
		}
	}

	DEBUG_OUT("Drawing starts at %zd, drawing ends at %zd\n", start_point, end_point);

	// Make sure we don't try to draw when there is a subset but no valid points
	// TODO: see if this check can be baked in somewhere else.
	if (start_point < 0 || end_point < 0 || end_point < start_point) {
		if ((start_point <= 0 && end_point < 0) || end_point < start_point) {
			DEBUG_OUT("Nothing to draw.\n");
		} else {
			ERROR_OUT("BUG: start point or end point is negative: start_point=%zd end_point=%zd\n", start_point, end_point);
		}

		return;
	}

	// track number of points drawn since break, so that drawing mode isn't
	// set twice if a disconnected data point comes right after a break
	// point
	size_t points_drawn = 0;

	for(i = start_point; i <= end_point; i++) {
		struct point *point = &data->points[i];
		DEBUG_OUT("Drawing point of type %d at index %zu\n", point->point_type, i);

		switch(point->point_type) {
			case POINT_BREAK:
				DEBUG_OUT("Drawing a data breakpoint with mode %d and thickness %f\n",
						point->b.mode, point->b.thickness);

				points_drawn = 0;
				off_incr = 0;
				xoff = 0;
				yoff = 0;
				zoff = 0;

				set_draw_mode(data, point->b.mode, point->b.thickness, 1);

				break;

			case POINT_DATA:
				DEBUG_OUT("Drawing a data point\n");

				if(point->p.disconnect && i > 0 && points_drawn > 0) {
					set_draw_mode(data, DRAW_CURRENT, -1, 1);
				}

				r = point->p.r;
				g = point->p.g;
				b = point->p.b;
				a = point->p.a;
				if (data->color_mode & COLOR_HUE) {
					apply_hue_color(subset_index, length, &r, &g, &b);
				}
				if (data->color_mode & COLOR_FADE) {
					apply_fade(subset_index, length, &a);
				}
				htColor(r, g, b, a * base_alpha * data->s_visible);

				glVertex3f(point->p.x + xoff, point->p.y + yoff, point->p.z + zoff);

				if (data->vector_interval > 0 && data->vector_offset >= 0 &&
						subset_index >= (size_t)data->vector_offset &&
						(subset_index - data->vector_offset) % data->vector_interval == 0) {
					draw_vector(data, point, xoff, yoff, zoff);
				}

				off_incr++;
				if (off_incr >= data->off_incr) {
					xoff += data->xoff;
					yoff += data->yoff;
					zoff += data->zoff;
					off_incr = 0;
				}

				subset_index++;

				points_drawn++;

				break;

			case POINT_GRID:
				points_drawn = 0;
				off_incr = 0;
				xoff = 0;
				yoff = 0;
				zoff = 0;

				glEnd();
				if(vis_state.grid.mode != GRID_NONE) {
					DEBUG_OUT("Drawing grid %p at index %zu\n", &point->g, i);

					// Grids have to be drawn *after* data for hidden lines and z-test to work.
					if (data->current_grid) {
						vis_draw_grid_and_axes(data, data->current_grid, NULL, base_alpha);
					}

					data->current_grid = &point->g;
				}
				set_draw_mode(data, DRAW_CURRENT, -1, 0);
				break;

			case POINT_AXES:
				points_drawn = 0;
				off_incr = 0;
				xoff = 0;
				yoff = 0;
				zoff = 0;

				glEnd();
				if(vis_state.axes.mode != AXES_NONE) {
					DEBUG_OUT("Drawing axes %p at index %zu\n", &point->a, i);

					// Axes have to be drawn *after* data for hidden lines and z-test to work.
					if (data->current_axes) {
						vis_draw_grid_and_axes(data, NULL, data->current_axes, base_alpha);
					}

					data->current_axes = &point->a;
				}
				set_draw_mode(data, DRAW_CURRENT, -1, 0);
				break;
		}
	}
}

static inline void smooth_rotation(float *orig, float *smooth)
{
	// Angles are clamped to [-180,180) at input, so we only need
	// to ensure that the prior angle is within 180 degrees of any
	// new angle.  This is done by adding or subtracting 360.0 in
	// the same direction as the difference if the difference is
	// greater than 180.  Thus, rotations continue in their intended
	// direction, as long as the rotation speed does not exceed half of the
	// display frame rate.
	float d = *orig - *smooth;
	if (fabs(d) > 180.0) {
		*smooth += copysign(360.0, d);
	}

	*smooth = *smooth * DATASET_SMOOTH_FACTOR + *orig * (1.0 - DATASET_SMOOTH_FACTOR);
}

#define smooth_scalar(orig, smooth) smooth_scalar_(orig, smooth, __FILE__, __LINE__, __func__)
static inline void smooth_scalar_(float *orig, float *smooth, const char *file, const size_t line, const char *func)
{
	if (isnan(*smooth) || isnan(*orig)) {
		ERROR_OUT("\e[33mSmoothed a NaN (orig=%f smooth=%f) at %s:%zu/%s!\e[0m\n", *orig, *smooth, file, line, func);
		*smooth = *orig;
	} else {
		*smooth = *smooth * DATASET_SMOOTH_FACTOR + *orig * (1.0 - DATASET_SMOOTH_FACTOR);
	}
}

void vis_update_dataset(struct dataset *d)
{
	smooth_scalar(&d->visible, &d->s_visible);
	if (fabs(d->s_visible - d->visible) < 0.00005) {
		d->s_visible = d->visible;
	}

	smooth_scalar(&d->x, &d->s_x);
	smooth_scalar(&d->y, &d->s_y);
	smooth_scalar(&d->z, &d->s_z);

	smooth_scalar(&d->xscale, &d->s_xs);
	smooth_scalar(&d->yscale, &d->s_ys);
	smooth_scalar(&d->zscale, &d->s_zs);

	smooth_rotation(&d->xrot, &d->s_xr);
	smooth_rotation(&d->yrot, &d->s_yr);
	smooth_rotation(&d->zrot, &d->s_zr);

	smooth_rotation(&d->pre_xrot, &d->s_pre_xr);
	smooth_rotation(&d->pre_yrot, &d->s_pre_yr);
	smooth_rotation(&d->pre_zrot, &d->s_pre_zr);
}

void vis_update_datasets(void)
{
	if (vis_state.dataset_scroll_accel) {
		// Accelerate
		vis_state.dataset_scroll += vis_state.dataset_scroll_accel;

		if (vis_state.dataset_scroll >= MAX_DATASET_SCROLL) {
			vis_state.dataset_scroll = MAX_DATASET_SCROLL;
		} else if (vis_state.dataset_scroll <= -MAX_DATASET_SCROLL) {
			vis_state.dataset_scroll = -MAX_DATASET_SCROLL;
		}
	} else if (vis_state.dataset_scroll > 0) {
		// Decelerate from positive
		vis_state.dataset_scroll -= 1;
	} else if (vis_state.dataset_scroll < 0) {
		// Decelerate from negative
		vis_state.dataset_scroll += 1;
	}

	struct dataset *d;
	const struct nl_fifo_element *marker = NULL;
	while((d = nl_fifo_next(vis_state.datasets, &marker))) {
		vis_update_dataset(d);
	}

	if (vis_state.dataset_scroll) {
		vis_scroll_dataset_subsets(vis_state.dataset_scroll);
	}
}

void vis_draw_label(struct dataset *data, struct label *l, float base_alpha)
{
	struct point *p;
	float x, y, z;
	ssize_t index;

	char variable_text[1024] = "";
	char *text = l->text;

	switch(l->mode) {
		case LABEL_XYZ:
			x = l->x;
			y = l->y;
			z = l->z;
			break;

		case LABEL_INDEX:
			// TODO: this code and the LABEL_SUBSET code could be refactored to remove and
			// simplify common code, especially w.r.t. index computation and bounds checks

			if (data == NULL) {
				ERROR_OUT("Indexed labels must have a dataset\n");
				return;
			}

			if (l->index < 0) {
				index = (ssize_t)data->num_valid_points + l->index;
			} else {
				index = l->index;
			}

			if (index < 0 || index >= (ssize_t)data->num_valid_points) {
				ERROR_OUT("Label index %zd is out of range %zu on dataset %d\n", l->index, data->num_valid_points, data->id);
				return;
			}

			if (data->subset_start != 0 || data->subset_length >= 0) {
				// FIXME: if these errors get printed under normal use, change them to DEBUG_OUT
				if (index < data->subset_start) {
					ERROR_OUT("Label index %zd is before the start of the visible subset %zd on dataset %d\n",
							l->index, data->subset_start, data->id);
					return;
				}

				if (data->subset_length >= 0 && index >= data->subset_start + data->subset_length) {
					ERROR_OUT("Label index %zd is after the end of the visible subset on dataset %d\n",
							l->index, data->id);
					return;
				}
			}

			p = &data->points[index];
			if (p->point_type != POINT_DATA) {
				ERROR_OUT("Label index %zd points to a type %d point, not a data point\n", l->index, (int)p->point_type);
				return;
			}

			x = p->p.x;
			y = p->p.y;
			z = p->p.z;

			// FIXME: This doesn't account for breaks/grids/axes
			if (data->off_incr > 0) {
				x += (index / data->off_incr) * data->xoff;
				y += (index / data->off_incr) * data->yoff;
				z += (index / data->off_incr) * data->zoff;
			}

			break;

		case LABEL_SUBSET:
			if (data == NULL) {
				ERROR_OUT("Relative indexed labels must have a dataset\n");
				return;
			}

			if (data->subset_start == 0 && data->subset_length == -1) {
				// Subset is disabled
				if (l->index < 0) {
					index = (ssize_t)data->num_valid_points + l->index;
				} else {
					index = l->index;
				}
			} else if (data->subset_length >= 0) {
				// Subset start and end are enabled
				if (l->index < 0) {
					index = data->subset_length + l->index;
				} else {
					index = l->index;
				}

				if (index >= data->subset_length) {
					ERROR_OUT("Relative label index %zd is out of range of subset length %zd on dataset %d\n",
							l->index, data->subset_length, data->id);
					return;
				}

				index += data->subset_start;
			} else {
				// Subset start is enabled but end is not
				if (l->index < 0) {
					index = (ssize_t)data->num_valid_points + l->index;
				} else {
					index = l->index;
				}

				index += data->subset_start;
			}

			if (index < 0 || index < data->subset_start || index >= (ssize_t)data->num_valid_points) {
				ERROR_OUT("Relative label index %zd (mapped to %zd) is out of dataset %d range %zd...%zu\n\n",
						l->index, index, data->id,
						MAX_NUM(data->subset_start, 0),
						data->num_valid_points);
				return;
			}

			p = &data->points[index];
			if (p->point_type != POINT_DATA) {
				ERROR_OUT("Relative label index %zd points to a type %d point, not a data point\n", l->index, (int)p->point_type);
				return;
			}

			x = p->p.x;
			y = p->p.y;
			z = p->p.z;

			// FIXME: This doesn't account for breaks/grids/axes
			if (data->off_incr > 0) {
				x += (l->index / data->off_incr) * data->xoff;
				y += (l->index / data->off_incr) * data->yoff;
				z += (l->index / data->off_incr) * data->zoff;
			}

			break;

		default:
			ERROR_OUT("Label index %zd on dataset %d has invalid mode 0x%x\n",
					l->index, data->id, l->mode);
			return;
	}

	// Variable substitution (only if the entire label is a single variable)
	if (l->text[0] == '$') {
		if (!strcmp(l->text, "$X$")) {
			snprintf(variable_text, ARRAY_SIZE(variable_text), "%.3f", -x);
		} else if (!strcmp(l->text, "$Y$")) {
			snprintf(variable_text, ARRAY_SIZE(variable_text), "%.3f", y);
		} else if (!strcmp(l->text, "$Z$")) {
			snprintf(variable_text, ARRAY_SIZE(variable_text), "%.3f", z);
		} else if (!strcmp(l->text, "$XY$")) {
			snprintf(variable_text, ARRAY_SIZE(variable_text), "%.3f, %.3f", -x, y);
		} else if (!strcmp(l->text, "$XZ$")) {
			snprintf(variable_text, ARRAY_SIZE(variable_text), "%.3f, %.3f", -x, z);
		} else if (!strcmp(l->text, "$ZY$")) {
			snprintf(variable_text, ARRAY_SIZE(variable_text), "%.3f, %.3f", z, y);
		} else if (!strcmp(l->text, "$ANGLE_XY$")) {
			float angle = atan2_degrees(y, -x);
			snprintf(variable_text, ARRAY_SIZE(variable_text), "%.1f\xb0", angle);
		} else if (!strcmp(l->text, "$ANGLE_XZ$")) {
			float angle = atan2_degrees(z, -x);
			snprintf(variable_text, ARRAY_SIZE(variable_text), "%.1f\xb0", angle);
		} else if (!strcmp(l->text, "$ANGLE_ZY$")) {
			float angle = atan2_degrees(y, z);
			snprintf(variable_text, ARRAY_SIZE(variable_text), "%.1f\xb0", angle);
		} else if (!strcmp(l->text, "$OFF$")) {
			variable_text[0] = 0;
			text = variable_text;
		}

		if (variable_text[0] != 0) {
			text = variable_text;
		}
	}

	glPushMatrix();

	glTranslatef(x, y, z);

	if (data != NULL) {
		vis_unapply_dataset_scalerot(data, 1, !l->rotate);
	}

	vis_unapply_scalerot(&vis_state.camera, data->id >= 0, data->id >= 0 && !l->rotate);

	if(l->marker >= 1) {
		glPointSize(l->marker);
		glBegin(GL_POINTS);

		if (l->shadow) {
			htColor(0, 0, 0, l->a * 0.9 * base_alpha * data->s_visible);
			glVertex2f(0.004, -0.004);
		}

		htColor(l->r, l->g, l->b, l->a * base_alpha * data->s_visible);
		glVertex2f(0, 0);
		glEnd();
	}

	glhtui_glyphset *font = l->mono ? vis_state.mono_font : vis_state.label_font;
	float scale = 30.0 / (float)font->pxheight; // allow changing font rendering size (started at 30)

	if (l->large) {
		scale *= 3.0 / 2.0;
	} else if (l->small) {
		scale *= 2.0 / 3.0;
	}

	glScalef(scale, scale, scale);

	// FIXME: this is scaling with Z and clipping edges of letters
	// maybe gluProject will be useful, with a glOrtho camera matrix

	// TODO: this might look better if more of the hoffset/voffset comes from the marker size
	glhtui_halign halign;
	float hoffset;
	if (l->right) {
		halign = GLHTUI_RIGHT;
		hoffset = -0.01 - l->marker * 0.001;
	} else if (l->center) {
		halign = GLHTUI_CENTER;
		hoffset = 0.0;
	} else {
		halign = GLHTUI_LEFT;
		hoffset = 0.01 + l->marker * 0.001;
	}

	// FIXME: This is wrong when newlines are present except for GLHTUI_TOP.
	glhtui_valign valign;
	float voffset;
	if (l->bottom) {
		valign = GLHTUI_BOTTOM;
		voffset = -0.005;
	} else if (l->vcenter) {
		valign = GLHTUI_MIDDLE;
		voffset = 0.005;
	} else {
		valign = GLHTUI_TOP;
		voffset = 0.01;
	}

	if (l->shadow) {
		draw_glyphset_string(
				text,
				font,
				halign,
				valign,
				FILTER_COLORS,
				(hoffset + 0.004) / scale, (voffset - 0.004) / scale, 0,
				0, 0, 0, l->a * 0.9 * base_alpha * data->s_visible
				);
	}

	draw_glyphset_string(
			text,
			font,
			halign,
			valign,
			USE_COLORS,
			hoffset / scale, voffset / scale, 0,
			l->r, l->g, l->b, l->a * base_alpha * data->s_visible
			);

	glDisable(GL_TEXTURE_2D);

	glPopMatrix();
}

// Used in vis_draw_dataset() to enable clipping when needed, if enabled for the dataset.
static void vis_enable_clipping(struct dataset *data)
{
	if (data->clip.have_xmin) {
		glEnable(GL_CLIP_PLANE0);
		glClipPlane(GL_CLIP_PLANE0, (GLdouble []){ 1, 0, 0, -data->clip.xmin });
	}
	if (data->clip.have_xmax) {
		glEnable(GL_CLIP_PLANE1);
		glClipPlane(GL_CLIP_PLANE1, (GLdouble []){ -1, 0, 0, data->clip.xmax });
	}
	if (data->clip.have_ymin) {
		glEnable(GL_CLIP_PLANE2);
		glClipPlane(GL_CLIP_PLANE2, (GLdouble []){ 0, 1, 0, -data->clip.ymin });
	}
	if (data->clip.have_ymax) {
		glEnable(GL_CLIP_PLANE3);
		glClipPlane(GL_CLIP_PLANE3, (GLdouble []){ 0, -1, 0, data->clip.ymax });
	}
	if (data->clip.have_zmin) {
		glEnable(GL_CLIP_PLANE4);
		glClipPlane(GL_CLIP_PLANE4, (GLdouble []){ 0, 0, 1, -data->clip.zmin });
	}
	if (data->clip.have_zmax) {
		glEnable(GL_CLIP_PLANE5);
		glClipPlane(GL_CLIP_PLANE5, (GLdouble []){ 0, 0, -1, data->clip.zmax });
	}
}

// Used in vis_draw_dataset() to disable clipping when needed.
static void vis_disable_clipping(struct dataset *data __attribute__((unused)))
{
	glDisable(GL_CLIP_PLANE0);
	glDisable(GL_CLIP_PLANE1);
	glDisable(GL_CLIP_PLANE2);
	glDisable(GL_CLIP_PLANE3);
	glDisable(GL_CLIP_PLANE4);
	glDisable(GL_CLIP_PLANE5);
}

void vis_draw_dataset(struct dataset *data, float base_alpha)
{
	DSET_LOCK_READ(data);

	if (data->last_frame == vis_state.draw_frame) {
		// FIXME: This message can't actually be printed for a cycle
		// because none of the datasets in the cycle will be drawn
		// (there cannot be a partial cycle because nodes can only have
		// one incoming edge).
		ERROR_OUT("\e[31mDataset %d was already drawn on frame %lu!  Possible parent cycle!\e[0m\n",
				data->id, vis_state.draw_frame);
		DSET_UNLOCK(data);
		return;
	}
	data->last_frame = vis_state.draw_frame;

	// FIXME: fading out is a bit janky because of the DST_ALPHA used for
	// drawing grids, and alpha and depth testing without depth sorting.
	if (base_alpha == 0 || data->s_visible == 0) {
		DEBUG_OUT("Dataset %d is hidden; not drawing.\n", data->id);
		DSET_UNLOCK(data);
		return;
	}

	DEBUG_OUT("Drawing dataset %d at base alpha %.3f\n", data->id, base_alpha);

	glMatrixMode(GL_MODELVIEW);
	glPushMatrix();

	glTranslatef(data->s_x, data->s_y, data->s_z);
	glRotatef(data->s_xr, 1, 0, 0);
	glRotatef(data->s_yr, 0, 1, 0);
	glRotatef(data->s_zr, 0, 0, 1);
	glScalef(data->s_xs, data->s_ys, data->s_zs);
	glRotatef(data->s_pre_xr, 1, 0, 0);
	glRotatef(data->s_pre_yr, 0, 1, 0);
	glRotatef(data->s_pre_zr, 0, 0, 1);

	vis_debug_dataset(data, 0, 1);

	// Clipping planes
	vis_enable_clipping(data);

	if (data->clear_depth) {
		// TODO: Draw a polygon so that the clipping planes are taken into account?
		glClear(GL_DEPTH_BUFFER_BIT);
	}

	data->current_grid = NULL;
	data->current_axes = NULL;

	if (data->stipple) {
		glEnable(GL_LINE_STIPPLE);
		glLineStipple((int)ceilf(data->thickness), 0xf0f0);
	}

	set_draw_mode(data, DRAW_DEFAULT, -1, 0);
	if(data->points == NULL) {
		/* Draw loading state if there is no data */
		draw_idle_animation(data, base_alpha);
	} else {
		/* Draw data */
		draw_points(data, base_alpha);
	}
	glEnd();

	glDisable(GL_LINE_STIPPLE);

	vis_disable_clipping(data);

	// Draw the last grid from a datapoint (grids come before data, but
	// have to be drawn after), and/or the default or global grid
	DEBUG_OUT("Drawing final grid and axes\n");
	vis_draw_grid_and_axes(data, data->current_grid, data->current_axes, base_alpha);

	struct grid *final_grid;
	if (data->grid.mode != GRID_DEFAULT) {
		DEBUG_OUT("Using dataset grid as final grid\n");
		final_grid = &data->grid;
	} else if (!data->has_grid) {
		DEBUG_OUT("Using default global grid as final grid\n");
		final_grid = &vis_state.grid;
	} else {
		DEBUG_OUT("No final grid to draw\n");
		final_grid = NULL;
	}

	struct axes *final_axes;
	if (data->axes.mode != AXES_DEFAULT) {
		DEBUG_OUT("Using dataset axes as final axes\n");
		final_axes = &data->axes;
	} else if (!data->has_axes) {
		DEBUG_OUT("Using default global axes as final axes\n");
		final_axes = &vis_state.axes;
	} else {
		DEBUG_OUT("No final axes to draw\n");
		final_axes = NULL;
	}

	vis_draw_grid_and_axes(data, final_grid, final_axes, base_alpha);

	// TODO: draw shadows against any wall-mode grids here

	// FIXME: green label points in polar_vs_rect.rb sometimes flicker to 0,0 when glhtui is idle; this may have been fixed with a driver update

	/* Draw labels */
	if (data->clip.clip_labels) {
		vis_enable_clipping(data);
	}
	set_depth_mode(data);
	glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
	glDepthFunc(GL_ALWAYS);
	struct label *l;
	const struct nl_fifo_element *marker = NULL;
	if(data->labels != NULL) {
		while((l = nl_fifo_next(data->labels, &marker))) {
			vis_draw_label(data, l, base_alpha);
		}
	}
	if (data->clip.clip_labels) {
		vis_disable_clipping(data);
	}

	glDepthFunc(GL_ALWAYS);
	glDepthMask(GL_TRUE);
	glDisable(GL_DEPTH_TEST);

	// Draw children of this dataset (the outer loop will skip them)
	const struct nl_fifo_element *iter = NULL;
	struct dataset *d;
	while ((d = nl_fifo_next(data->children, &iter)) != NULL) {
		DEBUG_OUT("Drawing child dataset %d of parent %d\n", d->id, data->id);
		if (d->parent != data) {
			ERROR_OUT("\e[31mBUG: Dataset %d child %d has parent %p but should be %p\n",
					data->id, d->id, d->parent, data);
		}

		vis_draw_dataset(d, base_alpha * data->s_visible);
	}

	char dataset_id[32];
	snprintf(dataset_id, 32, "Dataset %d", data->id);
	check_gl_errors(dataset_id);

	DSET_UNLOCK(data);

	glPopMatrix();
}
