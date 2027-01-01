/*
 * Matrix operations for the visualization layer.
 * (C)2022 Mike Bourgeous
 */
#include <math.h>

#include "vis.h"

const struct vis_mat4 vis_mat4_ident = {
	.v = {
		1, 0, 0, 0,
		0, 1, 0, 0,
		0, 0, 1, 0,
		0, 0, 0, 1
	}
};

const struct vis_mat4 vis_mat4_nan = {
	.v = {
		NAN, NAN, NAN, NAN,
		NAN, NAN, NAN, NAN,
		NAN, NAN, NAN, NAN,
		NAN, NAN, NAN, NAN
	}
};

const struct vis_vec4 vis_vec4_x = { .x = 1, .w = 1 };
const struct vis_vec4 vis_vec4_y = { .y = 1, .w = 1 };
const struct vis_vec4 vis_vec4_z = { .z = 1, .w = 1 };

ssize_t vis_vec_print(FILE *f, struct vis_vec4 v)
{
	char *s = vis_vec_to_s(v);
	if (!s) {
		return ENOMEM;
	}

	ssize_t ret = fprintf(f, "%s\n", s);
	if (ret < 0) {
		ret = -EIO;
	}

	free(s);

	return ret;
}

char *vis_vec_to_s(struct vis_vec4 v)
{
	char *buf = calloc(1, 256);
	if (CHECK_NULL(buf)) {
		ERRNO_OUT("Error allocating buffer for converting vector to string");
		return NULL;
	}

	// XXX Don't keep this if DEBUG!
#ifdef DEBUG
	snprintf(buf, 256, "{ .x = %.6f, .y = %.6f, .z = %.6f, .w = %.6f }", v.x, v.y, v.z, v.w);
#else
	snprintf(buf, 256, "{ .x = %.4f, .y = %.4f, .z = %.4f, .w = %.4f }", v.x, v.y, v.z, v.w);
#endif

	return buf;
}

// Returns length written on success, negative errno value on error
ssize_t vis_mat_print(FILE *f, struct vis_mat4 m)
{
	char *s = vis_mat_to_s(m);
	if (!s) {
		return ENOMEM;
	}

	ssize_t ret = fprintf(f, "%s", s);
	if (ret < 0) {
		ret = -EIO;
	}

	free(s);

	return ret;
}

// Returns NULL on error; uses Unicode box drawing characters.  The returned
// string must be free()d.
char *vis_mat_to_s(struct vis_mat4 m)
{
	char *buf = calloc(1, 1024);
	char num[32];
	size_t off = 0;

	if (CHECK_NULL(buf)) {
		ERRNO_OUT("Error allocating buffer for printing a matrix");
	}

	off += snprintf(buf + off, 1024 - off, "┌%48s  ┐\n", "");

	for (int row = 0; row < 4; row++) {
		off += snprintf(buf + off, 1024 - off, "│");

		for (int col = 0; col < 4; col++) {
#ifdef DEBUG // XXX don't keep
			snprintf(num, ARRAY_SIZE(num), "%+.6f", m.c[col][row]);
#else
			snprintf(num, ARRAY_SIZE(num), "%+.4f", m.c[col][row]);
#endif
			if (num[0] == '+') {
				num[0] = ' ';
			}
			off += snprintf(buf + off, 1024 - off, "%12s", num);
		}

		off += snprintf(buf + off, 1024 - off, "  │\n");
	}

	off += snprintf(buf + off, 1024 - off, "└%48s  ┘\n", "");

	return buf;
}

static int float_equalish(float a, float b, float range)
{
	return fabs(a - b) <= fabs(range);
}

// Returns 1 if a ~= b within +/- range, or if one of the matrices is all NaN
int vis_mat_equalish(struct vis_mat4 a, struct vis_mat4 b, float range)
{
	range = fabs(range);

	for(int i = 0; i < 16; i++) {
		// Using negated <= to detect NaN; any NaN presence is treated as inequality
		if (!(fabs(a.v[i] - b.v[i]) <= range)) {
			DEBUG_OUT("Matrices differ at index %d: |%f - %f| > %f\n", i, a.v[i], b.v[i], range);
			return 0;
		}
	}

	return 1;
}

// Returns 1 if a ~= b within +/- range
int vis_vec_equalish(struct vis_vec4 a, struct vis_vec4 b, float range)
{
	range = fabs(range);

	for(int i = 0; i < 4; i++) {
		// Using negated <= to detect NaN; any NaN presence is treated as inequality
		if (!(fabs(a.v[i] - b.v[i]) <= range)) {
			DEBUG_OUT("Vectors differ at index %d: |%f - %f| > %f\n", i, a.v[i], b.v[i], range);
			return 0;
		}
	}

	return 1;
}

// Multiplies a matrix non-destructively by a scalar constant.
struct vis_mat4 vis_mat_scale(struct vis_mat4 m, float c)
{
	struct vis_mat4 m2;

	for (int i = 0; i < 16; i++) {
		m2.v[i] = m.v[i] * c;
	}

	return m2;
}

// Multiplies a vector non-destructively by a scalar constant, except for W
// which is set to 1.
struct vis_vec4 vis_vec_scale(struct vis_vec4 v, float c)
{
	return (struct vis_vec4){ .x = v.x * c, .y = v.y * c, .z = v.z * c, .w = 1 };
}

// Multiplies two matrices
struct vis_mat4 vis_mat_mult(struct vis_mat4 a, struct vis_mat4 b)
{
	struct vis_mat4 m = {};

	for (int row = 0; row < 4; row++) {
		for (int col = 0; col < 4; col++) {
			for (int k = 0; k < 4; k++) {
				m.c[col][row] += a.c[k][row] * b.c[col][k];
			}
		}
	}

	return m;
}

// Multiplies a matrix by a column vector.  For transformation matrices, v.w
// should be set to 1.0.
struct vis_vec4 vis_mat_mult_vec(struct vis_mat4 m, struct vis_vec4 v)
{
	struct vis_vec4 v2 = {};

	for (int row = 0; row < 4; row++) {
		for (int k = 0; k < 4; k++) {
			v2.v[row] += m.c[k][row] * v.v[k];
		}
	}

	return v2;
}

// Swaps two rows of a 4x4 marix in-place (for Gauss-Jordan elimination)
static void swap_rows(struct vis_mat4 *m, int row1, int row2)
{
	if (row1 < 0 || row1 > 3 || row2 < 0 || row2 > 3) {
		ERROR_OUT("BUG: rows to swap are out of range (row1=%d row2=%d)\n", row1, row2);
		abort();
	}

	DEBUG_OUT("Swapping row %d with row %d\n", row1, row2);

	for (int i = 0; i < 4; i++) {
		float v = m->c[i][row1];
		m->c[i][row1] = m->c[i][row2];
		m->c[i][row2] = v;
	}
}

// Multiplies a row in-place by a constant value
static void mult_row(struct vis_mat4 *m, int row, float c)
{
	DEBUG_OUT("Multiplying row %d by %f\n", row, c);

	m->c[0][row] *= c;
	m->c[1][row] *= c;
	m->c[2][row] *= c;
	m->c[3][row] *= c;
}

// Adds a row, multiplied by c, to another row
static void add_row(struct vis_mat4 *m, int dest_row, int src_row, float c)
{
	DEBUG_OUT("Adding row %d, scaled by %f, to row %d\n", src_row, c, dest_row);

	for (int i = 0; i < 4; i++) {
		m->c[i][dest_row] += c * m->c[i][src_row];
	}
}

// Inverts a matrix; returns NaNs if the matrix is singular
// This algorithm is based on the algorithm described in pseudocode at
// https://en.wikipedia.org/wiki/Gaussian_elimination#Pseudocode
struct vis_mat4 vis_mat_invert(struct vis_mat4 m)
{
	struct vis_mat4 augment = vis_mat4_ident;

	// First convert into row echelon form
	for (int pr = 0, pc = 0; pr < 4 && pc < 4; pc++) {
		DEBUG_OUT("\e[1;33m--------------------------pr=\e[22m%d \e[1mpc=\e[22m%d\e[0m\n", pr, pc);

		// Find the row with the largest nonzero absolute value in the
		// pivot column.  The presence of such a row indicates nonzero
		// values in the pivot column that need to be eliminated by
		// scaled row addition.
		int max_row = -1;
		float max_val = 0;
		for (int i = pr; i < 4; i++) {
			float v = fabs(m.c[pc][i]);
			if (v > max_val) {
				max_row = i;
				max_val = v;
			}
		}

		DEBUG_OUT("\e[1;34mmax_row=\e[22m%d \e[1mmax_val=\e[22m%f\e[0m\n", max_row, max_val);

		// Swap the pivot row with the max row if it exists, then
		// subtract the pivot row from all the rows below, scaled to
		// cancel out the value in the pivot column
		if (max_row >= 0) {
			swap_rows(&m, pr, max_row);
			swap_rows(&augment, pr, max_row);

			float v = m.c[pc][pr];
			DEBUG_OUT("\e[31mLeading coefficient: \e[1m%f\e[0m\n", v);
			for (int i = pr + 1; i < 4; i++) {
				DEBUG_OUT("\e[33mValue at row \e[1m%d\e[22m: \e[1m%f\e[0m\n", i, m.c[pc][i]);

				float c = -m.c[pc][i] / v;

				DEBUG_OUT("\e[32mScale for row \e[1m%d\e[22m: \e[1m%f\e[0m\n", i, c);

				add_row(&m, i, pr, c);
				add_row(&augment, i, pr, c);
			}

			pr++;
		}
	}

	// Second, go bottom to top performing back substitution; this will put
	// NaNs in the matrix if there is a zero in the leading coefficient.
	for (int row = 3; row > 0; row--) {
		float v = m.c[row][row];
		DEBUG_OUT("\e[38;5;%dmLeading coefficient in row %d: %f\e[0m\n", 80 + 3 * row, row, v);

		for (int i = row - 1; i >= 0; i--) {
			float c = -m.c[row][i] / v;
			DEBUG_OUT("\e[38;5;%dmFactor to cancel in row %d: %f\e[0m\n", 7 * row + 92 + i, i, c);
			add_row(&m, i, row, c);
			add_row(&augment, i, row, c);
		}
	}

	// Finally, rescale each row so the original matrix is the identity matrix.
	for (int row = 0; row < 4; row++) {
		float v = m.c[row][row];
		mult_row(&m, row, 1.0 / v);
		mult_row(&augment, row, 1.0 / v);
	}

	return augment;
}

// Returns a rotation matrix of theta radians about the X axis
struct vis_mat4 vis_mat_x_rotation(float theta)
{
	return (struct vis_mat4){
		.v = {
			1, 0, 0, 0,
			0, cosf(theta), sinf(theta), 0,
			0, -sinf(theta), cosf(theta), 0,
			0, 0, 0, 1,
		}
	};
}

// Returns a rotation matrix of theta radians about the Y axis
struct vis_mat4 vis_mat_y_rotation(float theta)
{
	return (struct vis_mat4){
		.v = {
			cosf(theta), 0, -sinf(theta), 0,
			0, 1, 0, 0,
			sinf(theta), 0, cosf(theta), 0,
			0, 0, 0, 1,
		}
	};
}

// Returns a rotation matrix of theta radians about the Z axis.
struct vis_mat4 vis_mat_z_rotation(float theta)
{
	return (struct vis_mat4){
		.v = {
			cosf(theta), sinf(theta), 0, 0,
			-sinf(theta), cosf(theta), 0, 0,
			0, 0, 1, 0,
			0, 0, 0, 1,
		}
	};
}

// Returns a composite rotation matrix from rotating about x, y, and z in that
// order.  Values are in radians.  Apparently the usual order is z, y, x, but
// I've been using xyz in glhtui.
//
// https://en.wikipedia.org/wiki/Rotation_matrix#General_rotations
//
// I ultimately used sagemath to compute a symbolic matrix in the xyz order.
//
//     x = var('x')
//     y = var('y')
//     z = var('z')
//     a = matrix([[1, 0, 0], [0, cos(x), -sin(x)], [0, sin(x), cos(x)]])
//     b = matrix([[cos(y), 0, sin(y)], [0, 1, 0], [-sin(y), 0, cos(y)]])
//     c = matrix([[cos(z), -sin(z), 0], [sin(z), cos(z), 0], [0, 0, 1]])
//     a * b * c
//
//     [                        cos(y)*cos(z)                           -cos(y)*sin(z)            sin(y)]
//     [ cos(z)*sin(x)*sin(y) + cos(x)*sin(z)    -sin(x)*sin(y)*sin(z) + cos(x)*cos(z)    -cos(y)*sin(x)]
//     [-cos(x)*cos(z)*sin(y) + sin(x)*sin(z)     cos(x)*sin(y)*sin(z) + cos(z)*sin(x)     cos(x)*cos(y)]
struct vis_mat4 vis_mat_xyz_rotation(float x, float y, float z)
{
	float sx = sinf(x);
	float sy = sinf(y);
	float sz = sinf(z);
	float cx = cosf(x);
	float cy = cosf(y);
	float cz = cosf(z);

	return (struct vis_mat4){
		.v = {
			// column 1
			cy * cz,
			sx * sy * cz + cx * sz,
			-cx * sy * cz + sx * sz,
			0,

			// column 2
			-cy * sz,
			-sx * sy * sz + cx * cz,
			cx * sy * sz + sx * cz,
			0,

			// column 3
			sy,
			-sx * cy,
			cx * cy,
			0,

			// column 4
			0, 0, 0, 1
		}
	};
}

// Returns one of the two possible angles that could produce a given sine
// output value, with the alias parameter selecting which possible angle to
// return.
//
// If alias is zero, the range is -pi/2 to pi/2.  If alias is nonzero, the
// range is pi/2 to 3pi/2. (TODO: should this take pi..3pi/2 and move it below
// -pi/2?)
static float alias_asinf(float x, int alias)
{
	if (alias) {
		return M_PI - asinf(x);
	} else {
		return asinf(x);
	}
}

/*
// Returns one of the two possible angles that could produce a given cosine
// output value, with the alias parameter selecting which possible angle to
// return.
//
// If alias is zero, the range is 0 to pi.  If alias is nonzero, the range is
// -pi to 0.
static float alias_acosf(float x, int alias)
{
	if (alias) {
		return -acosf(x);
	} else {
		return acosf(x);
	}
}
*/

// Returns nonzero if v is outside the range [-1, 1].
#define CHECK_SINCOS_RANGE(v) check_sincos_range(v, #v)
static int check_sincos_range(float v, const char *name)
{
	if (v < -1.000001 || v > 1.000001 || !isfinite(v)) {
		INFO_OUT("\e[33m%s == %.12f (expecting -1..1)\n", name, v); // XXX DEBUG
		return 1;
	}

	return 0;
}

// See vis_clamp_angle for a version in degrees
static float clamp_radians(float r)
{
	float overage = 2.0 * M_PI * floorf((r + M_PI) / (2.0 * M_PI));
	return r - overage;
}

// XXX
#define INFO_XYZ_CHECK(xyz) \
	DEBUG_OUT("\e[38;5;153mChecking \e[1m" #xyz "=%f (%f*pi)\e[22m (s" #xyz "=%f, c" #xyz "=%f)\e[0m\n", \
			new_ ## xyz, new_ ## xyz / M_PI, s ## xyz, c ## xyz); // XXX

// Returns x, y, and z rotation angles in radians from a rotation matrix, such
// that x, y, and z could be applied again in that order (see
// vis_mat_xyz_rotation()).  The matrix must be a rotation-only matrix.
struct vis_vec4 vis_mat_xyz_from_rotation(struct vis_mat4 m)
{
	// We need to use both the sine and the cosine to determine the correct
	// angles.  In the case of the sine, a value of, say, -0.5 could mean
	// an angle of -pi/6 or 7pi/6.
	float sy = m.c[2][0];
	float sxcy = -m.c[2][1];
	float cxcy = m.c[2][2];
	float cysz = -m.c[1][0];
	float cycz = m.c[0][0];

	float new_x = NAN, new_y = NAN, new_z = NAN;

	float sx, cx, cy, sz, cz;

	int x_alias = 0, y_alias = 2, z_alias = 0; //XXX TODO delete unused variables

	DEBUG_OUT("\n\n\t\e[38;5;49m\e[1mMatrix->XYZ\e[22m -- Starting with sy=%f\e[0m\n", sy);
#ifdef DEBUG
	fprintf(stderr, "\e[38;5;49m");
	vis_mat_print(stderr, m);
	fprintf(stderr, "\e[0m\n");
#endif

	for (y_alias = 0; y_alias <= 1; y_alias++) {
		new_y = clamp_radians(alias_asinf(sy, y_alias));
		cy = cosf(new_y);

		INFO_XYZ_CHECK(y);

		// FIXME: handle the case when cos(y) is very close to or equals zero
		// TODO: what about other zeros?  Are these degenerate cases
		// where the other angles don't matter?
		sx = sxcy / cy;
		cx = cxcy / cy;
		sz = cysz / cy;
		cz = cycz / cy;

		/*
		sx = CLAMP(-1, 1, sx); // XXX
		cx = CLAMP(-1, 1, cx); // XXX
		sz = CLAMP(-1, 1, sz); // XXX
		cz = CLAMP(-1, 1, cz); // XXX

		// XXX
		if (sx == 1 || sx == -1) {
			cx = 0;
		}
		if (cx == 1 || cx == -1) {
			sx = 0;
		}
		if (sz == 1 || sz == -1) {
			cz = 0;
		}
		if (cz == 1 || cz == -1) {
			sz = 0;
		}
		*/

		new_x = atan2f(sx, cx);
		new_z = atan2f(sz, cz);

		INFO_XYZ_CHECK(x);
		INFO_XYZ_CHECK(z);

		// FIXME: when |cy| is really small, we get a lot of error in the other values
		// leading to computed sine/cosine values in the hundreds or thousands.  Either
		// choose the value for Y that minimizes the error in this case, or use a
		// different matrix cell/equation solution when cosine of Y is very small
		if (CHECK_SINCOS_RANGE(sx) | CHECK_SINCOS_RANGE(cx) |
				CHECK_SINCOS_RANGE(sz) | CHECK_SINCOS_RANGE(cz)) {
			INFO_OUT("\e[33msx=%f, cx=%f, sz=%f, cz=%f; this (%f) can't be the right value for Y\e[0m\n",
					sx, cx, sz, cz, new_y);
			if (fabs(cy) < 1e-4) {
				INFO_OUT("\e[33m\tfabscy is small!\n");
			}
			continue;
		}

		float new_cx = cosf(new_x);
		float new_cz = cosf(new_z);

#ifdef DEBUG
		// TODO: Maybe instead of seeking an exact solution I need to
		// make a few good guesses and do an optimization like least
		// squares or something
		float new_sx = sinf(new_x);
		float new_sz = sinf(new_z);
		DEBUG_OUT("\e[38;5;141mChecking sx=%f cx=%f sy=%f cy=%f sz=%f cz=%f\e[0m\n",
				sx, cx, sy, cy, sz, cz);
		DEBUG_OUT("\e[38;5;142m   n_sx=%f n_cx=%f n_sz=%f n_cz=%f\e[0m\n",
				new_sx, new_cx, new_sz, new_cz);
		DEBUG_OUT("\e[38;5;89msxcy=%f cxcy=%f cysz=%f cycz=%f\e[0m\n",
				sxcy, cxcy, cysz, cycz);
#endif

		if (!float_equalish(new_cx * cy, cxcy, 1e-4)) {
			INFO_OUT("\e[38;5;141mcx*cy (%f * %f = %f) != cxcy (%f)\e[0m\n",
					new_cx, cy, new_cx * cy, cxcy);
		}

		if (!float_equalish(cx, new_cx, 1e-4)) {
			INFO_OUT("\e[38;5;57mcos(x)=%f != cx=%f\e[0m\n", cosf(new_x), cx);
		}

		if (!float_equalish(cy * new_cz, cycz, 1e-4)) {
			INFO_OUT("\e[38;5;117mcy*cz (%f * %f) != cycz (%f)\e[0m\n", cy, cz, cycz);
		}

		if (!float_equalish(cz, new_cz, 1e-4)) {
			INFO_OUT("\e[38;5;63mcos(z)=%f) != cz=%f\e[0m\n", cosf(new_z), cz);
		}

		// If we made it here, we must have a valid solution
		DEBUG_OUT("\e[32mLooks like a solution: \e[1mxa=%d ya=%d za=%d\e[0m\n", x_alias, y_alias, z_alias);
		break;
	}

	DEBUG_OUT("\e[38;5;77mx_alias=%d y_alias=%d z_alias=%d x=%f y=%f z=%f\e[0m\n",
			x_alias, y_alias, z_alias, new_x, new_y, new_z);

	if (x_alias > 1 || y_alias > 1 || z_alias > 1 || !isfinite(new_x) || !isfinite(new_y) || !isfinite(new_z)) {
		ERROR_OUT("\e[38;5;173mDidn't find a solution for rotation sx=%f cx=%f sy=%f cy=%f sz=%f cz=%f:\n", sx, cx, sy, cy, sz, cz);
		ERROR_OUT("\e[38;5;177mxa=%d ya=%d za=%d\e[0m\n", x_alias, y_alias, z_alias);
		ERROR_OUT("\e[38;5;178mx=%f y=%f z=%f\e[0m\n", new_x, new_y, new_z);
		fprintf(stderr, "\e[38;5;176m");
		vis_mat_print(stderr, m);
		fprintf(stderr, "\e[0m\n");
		if (fabs(cy) < 1e-4) {
			ERROR_OUT("fabscy is so small!\n");
		}
	}

	return (struct vis_vec4){ .x = new_x, .y = new_y, .z = new_z };
}

// x, y, and z are rotation angles in radians about the X, Y, and Z axes,
// applied in that order.  Returns X, Y, and Z rotation angles to apply in the
// same XYZ order to undo the given rotation.
struct vis_vec4 vis_vec_reverse_rotation(float x, float y, float z)
{
	float cx = cosf(x);
	float cy = cosf(y);
	float cz = cosf(z);
	float sx = sinf(x);
	float sy = sinf(y);
	float sz = sinf(z);

	float c0r0 = cy * cz; // column 1 row 1 is cos(y) * cos(z)
	float c0r2 = -cx * sy * cz + sx * sz; // column 1 row 3 is -sin(y)
	float c1r2 = cx * sy * sz + sx * cz; // column 2 row 3 is sin(x) * cos(y)

	float new_sy = -c0r2;
	float new_y = asinf(new_sy);
	float new_cy = cosf(new_y);

	float new_sx = c1r2 / new_cy;
	float new_x = asinf(new_sx);

	float new_cz = c0r0 / new_cy;
	float new_z = acosf(new_cz); // TODO: Try to use asinf to preserve sign for small negative angles?

	return (struct vis_vec4){ .x = -new_x, .y = -new_y, .z = -new_z };
}

// Returns a scaling matrix that scales the X, Y, and Z axes by x, y, and z.
struct vis_mat4 vis_mat_xyz_scale(float x, float y, float z)
{
	struct vis_mat4 m = {
		.x = { .v = { x, 0, 0, 0 } },
		.y = { .v = { 0, y, 0, 0 } },
		.z = { .v = { 0, 0, z, 0 } },
		.w = { .v = { 0, 0, 0, 1 } }
	};

	return m;
}

// Returns a translation matrix that shifts by x, y, and z, as long as the
// multiplied vector has W set to 1.
struct vis_mat4 vis_mat_xyz_translation(float x, float y, float z)
{
	struct vis_mat4 m = {
		.x = { .v = { 1, 0, 0, 0 } },
		.y = { .v = { 0, 1, 0, 0 } },
		.z = { .v = { 0, 0, 1, 0 } },
		.w = { .v = { x, y, z, 1 } }
	};

	return m;
}
