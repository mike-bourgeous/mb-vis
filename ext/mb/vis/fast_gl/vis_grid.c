
#include "vis.h"

#include <float.h>

void vis_reset_axes(struct axes *axes)
{
	*axes = (struct axes) {
		.mode = AXES_INIT,

		.xmin = -1,
		.xcenter = 0,
		.xmax = 1,
		.xstep = 0.1,

		.ymin = -1,
		.ycenter = 0,
		.ymax = 1,
		.ystep = 0.1,

		.zmin = -1,
		.zcenter = 0,
		.zmax = 1,
		.zstep = 0.1,

		.x_axis = 1,
		.y_axis = 1,
		.z_axis = 1,

		.alpha = 1.0,

		.x_label = { 'x' },
		.y_label = { 'y' },
		.z_label = { 'z' },

		.hidden_lines = 1,
	};
}

void vis_reset_grid(struct grid *grid)
{
	*grid = (struct grid) {
		.mode = GRID_INIT,

		.alpha = 1.0,
		.line_size = 1.0,

		.r = 0.2,
		.g = 0.3,
		.b = 0.4,

		.xmin = -1,
		.xcenter = 0,
		.xmax = 1,
		.xstep = 0.5,

		.ymin = -1,
		.ycenter = 0,
		.ymax = 1,
		.ystep = 0.5,

		.zmin = -1,
		.zcenter = 0,
		.zmax = 1,
		.zstep = 0.5,

		// TODO: maybe face culling would be useful here
		.left_wall = 1,
		.right_wall = 0,
		.back_wall = 1,
		.front_wall = 0,
		.bottom_wall = 1,
		.top_wall = 0,

		.hidden_lines = 1,
	};
}



// The most lines to draw in each direction, for steps that are too small by mistake
#define MAX_GRID_LINES 10000
#define MAX_CUBE_LINES 1000 // Draws the square of this

static float axis_range(float min, float center, float max)
{
	return fmaxf(fabsf(max - min), fmaxf(fabsf(max - center), fabsf(center - min)));
}

// Returns the step, or 0 if it would take forever (or nearly so) to draw.
static float safe_step(float min, float center, float max, float step, float max_lines)
{
	float range = axis_range(min, center, max);
	float largest = fmaxf(fabsf(center), fmaxf(fabsf(min), fabsf(max)));

	// Adding a step that is too small doesn't change a large float
	if (!(step > 0) || range / step > max_lines || step <= largest * FLT_EPSILON) {
		return 0;
	}

	return step;
}

#define GRID_LOOP(g, d, add_max, min_inclusive, max_inclusive, block) do { \
	float d##_blw = trunc((g->d##center - g->d##min) / g->d##step); /* ticks below */ \
	float d##_abv = trunc((g->d##max + add_max - g->d##center) / g->d##step); /* ticks above */ \
	float d##_min = g->d##center - g->d##step * d##_blw; \
	float d##_max = g->d##center + g->d##step * d##_abv; \
	float d; \
	for(d = d##_min; d < d##_max; d += g->d##step) { \
		block \
	} \
	d = d##_max; \
	block \
	if (min_inclusive) { \
		d = g->d##min; \
		block \
	} \
	if (max_inclusive) { \
		d = g->d##max; \
		block \
	} \
} while(0)

static void cube_loop(float a_min, float a_center, float a_max, float a_step, float b_min, float b_center, float b_max, float b_step, struct grid *grid, void (*cb)(struct grid *, float, float))
{
	// Without a step (see safe_step), only draw the center and the edges
	a_step = a_step > 0 ? a_step : axis_range(a_min, a_center, a_max);
	b_step = b_step > 0 ? b_step : axis_range(b_min, b_center, b_max);

	for(float a = a_center; a < a_max + a_step; a += a_step) {
		a = MIN(a, a_max);
		for(float b = b_center; b < b_max + b_step; b += b_step) {
			b = MIN(b, b_max);
			cb(grid, a, b);
		}
		for(float b = b_center - b_step; b > b_min - b_step; b -= b_step) {
			b = MAX(b, b_min);
			cb(grid, a, b);
		}
	}
	for(float a = a_center - a_step; a > a_min - a_step; a -= a_step) {
		a = MAX(a, a_min);
		for(float b = b_center; b < b_max + b_step; b += b_step) {
			b = MIN(b, b_max);
			cb(grid, a, b);
		}
		for(float b = b_center - b_step; b > b_min - b_step; b -= b_step) {
			b = MAX(b, b_min);
			cb(grid, a, b);
		}
	}
}

static void grid_xz(struct grid *g, float x, float z)
{
	glVertex3f(x, g->ymin, z);
	glVertex3f(x, g->ymax, z);
}

static void grid_yz(struct grid *g, float y, float z)
{
	glVertex3f(g->xmin, y, z);
	glVertex3f(g->xmax, y, z);
}

static void grid_xy(struct grid *g, float x, float y)
{
	glVertex3f(x, y, g->zmin);
	glVertex3f(x, y, g->zmax);
}

// This would be so much easier with some templating or metaprogramming system,
// and with lambdas/blocks.
// TODO: when moving to modern OpenGL with vertex buffers, build up and
// deduplicate a list of lines
static void draw_grid_cube(struct grid *g)
{
	glBegin(GL_LINES);

	// Y-aligned lines
	cube_loop(g->xmin, g->xcenter, g->xmax, g->xstep, g->zmin, g->zcenter, g->zmax, g->zstep, g, grid_xz);

	// X-aligned lines
	cube_loop(g->ymin, g->ycenter, g->ymax, g->ystep, g->zmin, g->zcenter, g->zmax, g->zstep, g, grid_yz);

	// Z-aligned lines
	cube_loop(g->xmin, g->xcenter, g->xmax, g->xstep, g->ymin, g->ycenter, g->ymax, g->ystep, g, grid_xy);

	glEnd();
}

static void draw_grid_plane(struct grid *g)
{
	glBegin(GL_LINES);

	GRID_LOOP(g, x, 0.0, 1, 1, {
		if (g->back_wall) {
			// xy plane vertical lines
			glVertex3f(x, g->ymin, g->zcenter);
			glVertex3f(x, g->ymax, g->zcenter);
		}

		if (g->bottom_wall) {
			// xz plane front-back lines
			glVertex3f(x, g->ycenter, g->zmin);
			glVertex3f(x, g->ycenter, g->zmax);
		}
	});

	GRID_LOOP(g, y, 0.0, 1, 1, {
		if (g->back_wall) {
			// xy plane horizontal lines
			glVertex3f(g->xmin, y, g->zcenter);
			glVertex3f(g->xmax, y, g->zcenter);
		}

		if (g->left_wall) {
			// yz plane front-back lines
			glVertex3f(g->xcenter, y, g->zmin);
			glVertex3f(g->xcenter, y, g->zmax);
		}
	});

	GRID_LOOP(g, z, 0.0, 1, 1, {
		if (g->bottom_wall) {
			// xz plane left-right lines
			glVertex3f(g->xmin, g->ycenter, z);
			glVertex3f(g->xmax, g->ycenter, z);
		}

		if (g->left_wall) {
			// yz plane vertical lines
			glVertex3f(g->xcenter, g->ymin, z);
			glVertex3f(g->xcenter, g->ymax, z);
		}
	});

	glEnd();
}

static void draw_grid_wall(struct grid *g)
{
	glBegin(GL_LINES);

	GRID_LOOP(g, x, 0.0, 1, 1, {
		if (g->back_wall) {
			// xy plane vertical lines
			glVertex3f(x, g->ymin, g->zmin);
			glVertex3f(x, g->ymax, g->zmin);
		}

		if (g->bottom_wall) {
			// xz plane front-back lines
			glVertex3f(x, g->ymin, g->zmin);
			glVertex3f(x, g->ymin, g->zmax);
		}

		if (g->front_wall) {
			// xy plane vertical lines (front)
			glVertex3f(x, g->ymin, g->zmax);
			glVertex3f(x, g->ymax, g->zmax);
		}

		if (g->top_wall) {
			// xz plane front-back lines (top)
			glVertex3f(x, g->ymax, g->zmin);
			glVertex3f(x, g->ymax, g->zmax);
		}
	});

	GRID_LOOP(g, y, 0.0, 1, 1, {
		if (g->back_wall) {
			// xy plane horizontal lines
			glVertex3f(g->xmin, y, g->zmin);
			glVertex3f(g->xmax, y, g->zmin);
		}

		if (g->left_wall) {
			// yz plane front-back lines
			glVertex3f(g->xmin, y, g->zmin);
			glVertex3f(g->xmin, y, g->zmax);
		}

		if (g->front_wall) {
			// xy plane horizontal lines (front)
			glVertex3f(g->xmin, y, g->zmax);
			glVertex3f(g->xmax, y, g->zmax);
		}

		if (g->right_wall) {
			// yz plane front-back lines (right)
			glVertex3f(g->xmax, y, g->zmin);
			glVertex3f(g->xmax, y, g->zmax);
		}
	});

	GRID_LOOP(g, z, 0.0, 1, 1, {
		if (g->bottom_wall) {
			// xz plane left-right lines
			glVertex3f(g->xmin, g->ymin, z);
			glVertex3f(g->xmax, g->ymin, z);
		}

		if (g->left_wall) {
			// yz plane vertical lines
			glVertex3f(g->xmin, g->ymin, z);
			glVertex3f(g->xmin, g->ymax, z);
		}

		if (g->top_wall) {
			// xz plane left-right lines (top)
			glVertex3f(g->xmin, g->ymax, z);
			glVertex3f(g->xmax, g->ymax, z);
		}

		if (g->right_wall) {
			// yz plane vertical lines (right)
			glVertex3f(g->xmax, g->ymin, z);
			glVertex3f(g->xmax, g->ymax, z);
		}
	});

	glEnd();
}

// Draws a circle of radius r on the X/Y plane, centered at (xc, yc, zc).
static void draw_ellipse(float xc, float yc, float zc, float rx, float ry)
{
	glBegin(GL_LINE_LOOP);
	for (int deg = 0; deg < 360; deg++) {
		float a = deg * M_PI / 180.0;
		float x = rx * cosf(a) + xc;
		float y = ry * sinf(a) + yc;
		glVertex3f(x, y, zc);
	}
	glEnd();
}

static void draw_grid_polar(struct grid *g)
{
	glEnable(GL_CLIP_PLANE0);
	glClipPlane(GL_CLIP_PLANE0, (GLdouble []){ 1, 0, 0, -g->xmin });

	glEnable(GL_CLIP_PLANE1);
	glClipPlane(GL_CLIP_PLANE1, (GLdouble []){ -1, 0, 0, g->xmax });

	glEnable(GL_CLIP_PLANE2);
	glClipPlane(GL_CLIP_PLANE2, (GLdouble []){ 0, 1, 0, -g->ymin });

	glEnable(GL_CLIP_PLANE3);
	glClipPlane(GL_CLIP_PLANE3, (GLdouble []){ 0, -1, 0, g->ymax });

	// Maximum radius is whatever corner is furthest away from the center
	float xd1 = g->xmax - g->xcenter;
	float xd2 = g->xcenter - g->xmin;
	float yd1 = g->ymax - g->ycenter;
	float yd2 = g->ycenter - g->ymin;
	float r1 = sqrtf(xd1 * xd1 + yd1 * yd1);
	float r2 = sqrtf(xd1 * xd1 + yd2 * yd2);
	float r3 = sqrtf(xd2 * xd2 + yd1 * yd1);
	float r4 = sqrtf(xd2 * xd2 + yd2 * yd2);
	float rmax = MAX_NUM(MAX_NUM(r1, r2), MAX_NUM(r3, r4));

	float rstep = MIN_NUM(g->xstep, g->ystep);
	int steps = (int)ceilf(rmax / rstep);
	float aspect = g->xstep / g->ystep;

	// Draw circles and rays with clipping enabled, so we don't have to
	// compute their intersections with the grid boundaries
	for(int i = 1; i <= steps; i++) {
		float rx = g->xstep * i;
		float ry = g->ystep * i;
		draw_ellipse(g->xcenter, g->ycenter, g->zcenter, rx, ry);
	}

	// TODO: Maybe allow specifying the degree step or number of divisions
	glBegin(GL_LINES);
	for(int deg = 0; deg < 360; deg += 15) {
		float a = deg * M_PI / 180.0;
		float xo = rmax * cosf(a);
		float yo = rmax * sinf(a);

		if (aspect > 1) {
			xo *= aspect;
		} else {
			yo /= aspect;
		}

		glVertex3f(g->xcenter, g->ycenter, g->zcenter);
		glVertex3f(g->xcenter + xo, g->ycenter + yo, g->zcenter);
	}
	glEnd();

	glDisable(GL_CLIP_PLANE0);
	glDisable(GL_CLIP_PLANE1);
	glDisable(GL_CLIP_PLANE2);
	glDisable(GL_CLIP_PLANE3);

	// Draw the outer boundary with clipping disabled, otherwise the
	// boundary will flicker due to coordinate imprecision and antialiasing
	glBegin(GL_LINE_LOOP);
	glVertex3f(g->xmin, g->ymin, g->zcenter);
	glVertex3f(g->xmax, g->ymin, g->zcenter);
	glVertex3f(g->xmax, g->ymax, g->zcenter);
	glVertex3f(g->xmin, g->ymax, g->zcenter);
	glEnd();
}

static void draw_grid_lines(struct grid *original)
{
	struct grid safe = *original;
	struct grid *g = &safe;
	float max_lines = g->mode == GRID_CUBE ? MAX_CUBE_LINES : MAX_GRID_LINES;

	g->xstep = safe_step(g->xmin, g->xcenter, g->xmax, g->xstep, max_lines);
	g->ystep = safe_step(g->ymin, g->ycenter, g->ymax, g->ystep, max_lines);
	g->zstep = safe_step(g->zmin, g->zcenter, g->zmax, g->zstep, max_lines);

	switch(g->mode) {
		case GRID_CUBE:
			draw_grid_cube(g);
			break;

		case GRID_PLANE:
			draw_grid_plane(g);
			break;

		case GRID_WALL:
			draw_grid_wall(g);
			break;

		case GRID_POLAR:
			draw_grid_polar(g);
			break;

		case GRID_NONE:
		case GRID_DEFAULT:
			break;
	}
}

// if zcenter is nonzero, then the back wall will be drawn at the grid's Z center instead of Zmin.
static void draw_grid_wall_poly(struct grid *g, int zcenter)
{
	// TODO: consider always drawing at the back based on scene rotation e.g. using face culling and glPolygonMode
	// TODO: shade/light walls
	// TODO: cast orthographic shadows from points on walls?

	// Floor
	if (g->bottom_wall) {
		glBegin(GL_TRIANGLE_STRIP);
		glVertex3f(g->xmin, g->ymin, g->zmin);
		glVertex3f(g->xmin, g->ymin, g->zmax);
		glVertex3f(g->xmax, g->ymin, g->zmin);
		glVertex3f(g->xmax, g->ymin, g->zmax);
		glEnd();
	}

	// Back wall
	if (g->back_wall) {
		glBegin(GL_TRIANGLE_STRIP);
		glVertex3f(g->xmin, g->ymin, zcenter ? g->zcenter : g->zmin);
		glVertex3f(g->xmax, g->ymin, zcenter ? g->zcenter : g->zmin);
		glVertex3f(g->xmin, g->ymax, zcenter ? g->zcenter : g->zmin);
		glVertex3f(g->xmax, g->ymax, zcenter ? g->zcenter : g->zmin);
		glEnd();
	}

	// Left wall
	if (g->left_wall) {
		glBegin(GL_TRIANGLE_STRIP);
		glVertex3f(g->xmin, g->ymin, g->zmin);
		glVertex3f(g->xmin, g->ymin, g->zmax);
		glVertex3f(g->xmin, g->ymax, g->zmin);
		glVertex3f(g->xmin, g->ymax, g->zmax);
		glEnd();
	}

	// Ceiling
	if (g->top_wall) {
		glBegin(GL_TRIANGLE_STRIP);
		glVertex3f(g->xmin, g->ymax, g->zmin);
		glVertex3f(g->xmin, g->ymax, g->zmax);
		glVertex3f(g->xmax, g->ymax, g->zmin);
		glVertex3f(g->xmax, g->ymax, g->zmax);
		glEnd();
	}

	// Front wall
	if (g->front_wall) {
		glBegin(GL_TRIANGLE_STRIP);
		glVertex3f(g->xmin, g->ymin, g->zmax);
		glVertex3f(g->xmax, g->ymin, g->zmax);
		glVertex3f(g->xmin, g->ymax, g->zmax);
		glVertex3f(g->xmax, g->ymax, g->zmax);
		glEnd();
	}

	// Right wall
	if (g->right_wall) {
		glBegin(GL_TRIANGLE_STRIP);
		glVertex3f(g->xmax, g->ymin, g->zmin);
		glVertex3f(g->xmax, g->ymin, g->zmax);
		glVertex3f(g->xmax, g->ymax, g->zmin);
		glVertex3f(g->xmax, g->ymax, g->zmax);
		glEnd();
	}
}

static void draw_grid_polys(struct grid *g)
{
	switch(g->mode) {
		case GRID_CUBE:
			break;

		case GRID_PLANE:
			break;

		case GRID_WALL:
			draw_grid_wall_poly(g, 0);
			break;

		case GRID_POLAR:
			draw_grid_wall_poly(g, 1);
			break;

		case GRID_NONE:
		case GRID_DEFAULT:
			break;
	}
}

static void draw_grid_labels(__attribute__((unused)) struct dataset *data, __attribute__((unused)) struct grid *g)
{
	// TODO: allow labeling grid lines
}

static void draw_axes_full(struct dataset *data, struct axes *a)
{
	float xtick = 0.01, ytick = 0.01;

	if (data != NULL) {
		xtick /= data->s_xs;
		ytick /= data->s_ys;
	}

	glLineWidth(2);

	glBegin(GL_LINES);

	if (a->x_axis) {
		glVertex3f(a->xmin, a->ycenter, a->zcenter);
		glVertex3f(a->xmax, a->ycenter, a->zcenter);
	}

	if (a->y_axis) {
		glVertex3f(a->xcenter, a->ymin, a->zcenter);
		glVertex3f(a->xcenter, a->ymax, a->zcenter);
	}

	if (a->z_axis) {
		glVertex3f(a->xcenter, a->ycenter, a->zmin);
		glVertex3f(a->xcenter, a->ycenter, a->zmax);
	}

	glEnd();

	glLineWidth(1);

	glBegin(GL_LINES);

	if (a->x_axis) {
		GRID_LOOP(a, x, 0.0, 0, 0, {
			glVertex3f(x, a->ycenter - ytick, a->zcenter);
			glVertex3f(x, a->ycenter + ytick, a->zcenter);
		});
	}

	if (a->y_axis) {
		GRID_LOOP(a, y, 0.0, 0, 0, {
			glVertex3f(a->xcenter - xtick, y, a->zcenter);
			glVertex3f(a->xcenter + xtick, y, a->zcenter);
		});
	}

	if (a->z_axis) {
		GRID_LOOP(a, z, 0.0, 0, 0, {
			glVertex3f(a->xcenter - xtick, a->ycenter, z);
			glVertex3f(a->xcenter + xtick, a->ycenter, z);
		});
	}

	glEnd();
}

static void draw_axes_wall(struct dataset *data, struct axes *a)
{
	float xtick = 0.02, ytick = 0.02, ztick = 0.02;

	if (data != NULL) {
		xtick /= data->s_xs;
		ytick /= data->s_ys;
		ztick /= data->s_zs;
	}
	// TODO: select which axes to draw where based on orientation of the graph?

	glLineWidth(2);

	glBegin(GL_LINES);

	// X axis
	if (a->x_axis) {
		glVertex3f(a->xmin, a->ymin, a->zmin);
		glVertex3f(a->xmax + 0.1, a->ymin, a->zmin);
	}

	// Y axis
	if (a->y_axis) {
		glVertex3f(a->xmin, a->ymin, a->zmin);
		glVertex3f(a->xmin, a->ymax + 0.1, a->zmin);
	}

	// Z axis
	if (a->z_axis) {
		glVertex3f(a->xmin, a->ymin, a->zmin);
		glVertex3f(a->xmin, a->ymin, a->zmax + 0.1);
	}

	glEnd();

	glLineWidth(1);

	glBegin(GL_LINES);

	// X axis tick marks
	if (a->x_axis) {
		GRID_LOOP(a, x, 0.05, 0, 0, {
			glVertex3f(x, a->ymin, a->zmin);
			glVertex3f(x, a->ymin + xtick, a->zmin);
			glVertex3f(x, a->ymin, a->zmin);
			glVertex3f(x, a->ymin, a->zmin + xtick);
		});
	}

	// Y axis tick marks
	if (a->y_axis) {
		GRID_LOOP(a, y, 0.05, 0, 0, {
			glVertex3f(a->xmin, y, a->zmin);
			glVertex3f(a->xmin + xtick, y, a->zmin);
			glVertex3f(a->xmin, y, a->zmin);
			glVertex3f(a->xmin, y, a->zmin + ztick);
		});
	}

	// Z axis tick marks
	if (a->z_axis) {
		GRID_LOOP(a, z, 0.05, 0, 0, {
			glVertex3f(a->xmin, a->ymin, z);
			glVertex3f(a->xmin + xtick, a->ymin, z);
			glVertex3f(a->xmin, a->ymin, z);
			glVertex3f(a->xmin, a->ymin + ytick, z);
		});
	}

	glEnd();

	glLineWidth(1);
}

static void draw_axes_lines(struct dataset *data, struct axes *original)
{
	struct axes safe = *original;
	struct axes *a = &safe;

	a->xstep = safe_step(a->xmin, a->xcenter, a->xmax, a->xstep, MAX_GRID_LINES);
	a->ystep = safe_step(a->ymin, a->ycenter, a->ymax, a->ystep, MAX_GRID_LINES);
	a->zstep = safe_step(a->zmin, a->zcenter, a->zmax, a->zstep, MAX_GRID_LINES);

	switch(a->mode) {
		case AXES_NORMAL:
			draw_axes_full(data, a);
			break;

		case AXES_WALL:
			draw_axes_wall(data, a);
			break;

		case AXES_NONE:
		case AXES_DEFAULT:
			break;
	};
}

static void draw_axes_labels(struct dataset *data, struct axes *ax, float r, float g, float b, float a)
{
	float xoff = 0.04, yoff = 0.05, zoff = 0.05;

	if (ax->mode == AXES_NORMAL) {
		xoff = 0.01;
		yoff = 0.04;
	}

	if (data != NULL) {
		xoff /= data->s_xs;
		yoff /= data->s_ys;
		zoff /= data->s_zs;
	}

	switch(ax->mode) {
		case AXES_NORMAL:
			if (ax->x_axis && strcmp(ax->x_label, "$OFF$")) {
				vis_draw_label(data, &(struct label){
						.x = ax->xmax + xoff, .y = ax->ycenter, .z = ax->zcenter,
						.r = r, .g = g, .b = b, .a = a,
						.center = 0, .vcenter = 1, .text = ax->x_label
						},
						1.0
						);
			}
			if (ax->y_axis && strcmp(ax->y_label, "$OFF$")) {
				vis_draw_label(data, &(struct label){
						.x = ax->xcenter, .y = ax->ymax + yoff, .z = ax->zcenter,
						.r = r, .g = g, .b = b, .a = a,
						.center = 1, .vcenter = 1, .text = ax->y_label
						},
						1.0
						);
			}
			if (ax->z_axis && strcmp(ax->z_label, "$OFF$")) {
				vis_draw_label(data, &(struct label){
						.x = ax->xcenter, .y = ax->ycenter, .z = ax->zmax + zoff,
						.r = r, .g = g, .b = b, .a = a,
						.center = 1, .vcenter = 1, .text = ax->z_label
						},
						1.0
						);
			}
			break;

		case AXES_WALL:
			if (ax->x_axis && strcmp(ax->x_label, "$OFF$")) {
				vis_draw_label(data, &(struct label){
						.x = ax->xmax + xoff * 3, .y = ax->ymin, .z = ax->zmin,
						.r = r, .g = g, .b = b, .a = a,
						.center = 0, .vcenter = 1, .text = ax->x_label
						},
						1.0
						);
			}
			if (ax->y_axis && strcmp(ax->y_label, "$OFF$")) {
				vis_draw_label(data, &(struct label){
						.x = ax->xmin, .y = ax->ymax + yoff * 3, .z = ax->zmin,
						.r = r, .g = g, .b = b, .a = a,
						.center = 1, .vcenter = 1, .text = ax->y_label
						},
						1.0
						);
			}
			if (ax->z_axis && strcmp(ax->z_label, "$OFF$")) {
				vis_draw_label(data, &(struct label){
						.x = ax->xmin, .y = ax->ymin, .z = ax->zmax + zoff * 3,
						.r = r, .g = g, .b = b, .a = a,
						.center = 1, .vcenter = 1, .text = ax->z_label
						},
						1.0
						);
			}
			break;

		case AXES_NONE:
		case AXES_DEFAULT:
			break;
	}
}

void vis_draw_grid_and_axes(struct dataset *data, struct grid *g, struct axes *a, float base_alpha)
{
	DEBUG_OUT("Drawing grid %p and axes %p with dataset %p/%d at base alpha %.3f\n",
			g, a, data, data == NULL ? -9 : data->id, base_alpha);

	glEnable(GL_DEPTH_TEST);
	glDepthMask(GL_FALSE);

	glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

	// Draw hidden lines
	glEnable(GL_LINE_STIPPLE);
	glLineStipple(1, 0xf0f0);

	glDepthFunc(GL_GEQUAL);
	if(g && g->hidden_lines) {
		glBlendFuncSeparate(GL_ONE_MINUS_DST_ALPHA, GL_ONE, GL_ONE_MINUS_DST_ALPHA, GL_ONE);
		htPremul(0.75, 0.75, 0.75, g->alpha * 0.7 * base_alpha * data->s_visible);
		draw_grid_polys(g);

		glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
		htColor(0.0, 0.0, 0.0, g->alpha * 0.15 * base_alpha * data->s_visible);
		glLineWidth(MAX(0.1, g->line_size));
		draw_grid_lines(g);
		glLineWidth(1);
		draw_grid_labels(data, g);
	}
	if(a && a->hidden_lines) {
		htColor(0.0, 0.0, 0.0, a->alpha * 0.15 * base_alpha * data->s_visible);
		draw_axes_lines(data, a);
		draw_axes_labels(data, a, 0, 0, 0, a->alpha * 0.15 * base_alpha * data->s_visible);
	}

	glLineStipple(1, 0xffff);

	// Draw visible lines
	glDepthFunc(GL_LEQUAL);
	if (g) {
		htColor(g->r, g->g, g->b, g->alpha * 0.7 * base_alpha * data->s_visible);
		draw_grid_polys(g);

		htColor(g->r / 3, g->g / 3, g->b / 3, g->alpha * 1.0 * base_alpha * data->s_visible);
		glLineWidth(MAX(0.1, g->line_size));
		draw_grid_lines(g);
		glLineWidth(1);

		glDepthMask(GL_TRUE);
		draw_grid_labels(data, g);
		glDepthMask(GL_FALSE);
	}
	if (a) {
		htColor(0.6, 0.6, 0.6, a->alpha * 1.0 * base_alpha * data->s_visible);
		draw_axes_lines(data, a);

		glDepthMask(GL_TRUE);
		draw_axes_labels(data, a, 0.6, 0.6, 0.6, a->alpha * 1.0 * base_alpha * data->s_visible);
		glDepthMask(GL_FALSE);
	}

	glDisable(GL_LINE_STIPPLE);
	glDisable(GL_DEPTH_TEST);
	glDepthMask(GL_TRUE);
}

void vis_debug_grid(struct grid *g, int forced)
{
#ifdef DEBUG
	const int debug = 1;
#else
	const int debug = 0;
#endif

	if (debug || forced) {
		PRINT_OUT("\n\tmode = %d\n"
				"\talpha = %f\tline_size = %f\n"
				"\tr = %f\tg = %f\tb = %f\n"
				"\txmin = %f\txcen = %f\txmax = %f\txstep=%f\n"
				"\tymin = %f\tycen = %f\tymax = %f\tystep=%f\n"
				"\tzmin = %f\tzcen = %f\tzmax = %f\tzstep=%f\n"
				"\tleft = %d\tright = %d\n"
				"\tback = %d\tfront = %d\n"
				"\tbottom = %d\ttop = %d\n"
				"\thidden_lines = %d\n",
				g->mode,
				g->alpha, g->line_size,
				g->r, g->g, g->b,
				g->xmin, g->xcenter, g->xmax, g->xstep,
				g->ymin, g->ycenter, g->ymax, g->ystep,
				g->zmin, g->zcenter, g->zmax, g->zstep,
				g->left_wall, g->right_wall,
				g->back_wall, g->front_wall,
				g->bottom_wall, g->top_wall,
				g->hidden_lines
			);
	}
}

void vis_debug_axes(DEBUG_UNUSED struct axes *a, int forced)
{
#ifdef DEBUG
	const int debug = 1;
#else
	const int debug = 0;
#endif

	if (debug || forced) {
		PRINT_OUT("\n\tmode = %d\n"
				"\txmin = %f\txcen = %f\txmax = %f\txstep=%f\n"
				"\tymin = %f\tycen = %f\tymax = %f\tystep=%f\n"
				"\tzmin = %f\tzcen = %f\tzmax = %f\tzstep=%f\n"
				"\tx_axis = %d\ty_axis = %d\tz_axis = %d\n"
				"\tx_label = %s\ty_label = %s\tz_label = %s\n"
				"\thidden_lines = %d\n",
				a->mode,
				a->xmin, a->xcenter, a->xmax, a->xstep,
				a->ymin, a->ycenter, a->ymax, a->ystep,
				a->zmin, a->zcenter, a->zmax, a->zstep,
				a->x_axis, a->y_axis, a->z_axis,
				a->x_label, a->y_label, a->z_label,
				a->hidden_lines
			);
	}
}
