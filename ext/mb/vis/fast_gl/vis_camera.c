/*
 * Camera management and smoothing for the visualization layer.
 * (C)2020 Mike Bourgeous
 */

#include "vis.h"

#define SCALE_OFFSET 1.15
#define ROT_OFFSET 0.1
#define FOV_OFFSET 1.1
#define ZOOM_OFFSET 0.5

#define DEFAULT_XTRANS 0.0
#define DEFAULT_YTRANS 0.03
#define DEFAULT_YSPAN 4.0
#define DEFAULT_XSCALE 1.0
#define DEFAULT_YSCALE 1.0
#define DEFAULT_ZSCALE 1.0
#define DEFAULT_XROT 0.0
#define DEFAULT_YROT 0.0
#define DEFAULT_ZROT 0.0
#define DEFAULT_FOV 35.0
#define DEFAULT_ZOOM 0

void vis_init_camera(struct camera *camera)
{
	vis_reset_camera(camera);

	// Make first load use constant FOV and zoom in using x/y/zscale
	for(size_t i = 0; i < CAM_BUF_SIZE; i++) {
		camera->buffer[i].yspan = DEFAULT_YSPAN;
		camera->buffer[i].fov = camera->input.fov;
	}

	camera->sum.yspan = DEFAULT_YSPAN * CAM_BUF_SIZE;
	camera->sum.fov = camera->input.fov * CAM_BUF_SIZE;
}

void vis_reset_camera(struct camera *camera)
{
	camera->input.xtrans = DEFAULT_XTRANS;
	camera->input.ytrans = DEFAULT_YTRANS;
	camera->input.yspan = DEFAULT_YSPAN;
	camera->input.xscale = DEFAULT_XSCALE;
	camera->input.yscale = DEFAULT_YSCALE;
	camera->input.zscale = DEFAULT_ZSCALE;
	camera->input.xrot = DEFAULT_XROT;
	camera->input.yrot = DEFAULT_YROT;
	camera->input.zrot = DEFAULT_ZROT;
	camera->input.xrv = 0;
	camera->input.yrv = 0;
	camera->input.zrv = 0;

	camera->input.fov = DEFAULT_FOV;
	camera->input.zoom = DEFAULT_ZOOM;

	camera->orig = camera->input;

	// Rotational velocity needs to be zero for the reset to work
	for(size_t i = 0; i < CAM_BUF_SIZE; i++) {
		camera->buffer[i].xrv = 0;
		camera->buffer[i].yrv = 0;
		camera->buffer[i].zrv = 0;
	}
	camera->sum.xrv = 0;
	camera->sum.yrv = 0;
	camera->sum.zrv = 0;
}

// Returns the rotation to use now so that the camera will land on the target
// rotation after coasting by the given angle, turning in whichever direction
// is closest to the current rotation.
static float landing_angle(float current, float target, float coast)
{
	return current + vis_clamp_angle(target - coast - current, NULL);
}

// Undoes changes made by the user, returning to the state set by the last
// camera command.  A spinning camera slows down gradually.
void vis_restore_camera(struct camera *camera)
{
	struct camera_state current = camera->input;
	float xcoast = 0, ycoast = 0, zcoast = 0;

	// The moving average of rotational velocity will keep rotating the
	// camera until old velocities leave the buffer.  Each velocity is used
	// once for every frame it has left, except for the oldest, which is
	// replaced before it can be used again.
	for(size_t i = 0; i < CAM_BUF_SIZE; i++) {
		struct camera_state *old = &camera->buffer[(camera->buf_ptr + i) % CAM_BUF_SIZE];
		float weight = (float)i / CAM_BUF_SIZE;

		xcoast += (old->xrv - camera->orig.xrv) * weight;
		ycoast += (old->yrv - camera->orig.yrv) * weight;
		zcoast += (old->zrv - camera->orig.zrv) * weight;
	}

	camera->input = camera->orig;
	camera->input.xrot = landing_angle(current.xrot, camera->orig.xrot, xcoast);
	camera->input.yrot = landing_angle(current.yrot, camera->orig.yrot, ycoast);
	camera->input.zrot = landing_angle(current.zrot, camera->orig.zrot, zcoast);
}

// If preserve_scale is zero, then the zoom will change to make the plane at
// Z=0 shrink or grow with fov (see vis_zoom_camera()).
void vis_set_camera_fov(struct camera *camera, float fov)
{
	camera->input.fov = fov;
	DEBUG_OUT("FOV changed to %f, zoom changed to %f\n", fov, camera->input.zoom);
}

// yspan is the height of a plane that should be visible at Z=0
void vis_set_camera_pos(struct camera *camera, float xtrans, float ytrans, float yspan)
{
	camera->input.xtrans = xtrans;
	camera->input.ytrans = ytrans;
	camera->input.yspan = yspan;
}

void vis_set_camera_rot(struct camera *camera, float xrot, float yrot, float zrot)
{
	camera->input.xrot = xrot;
	camera->input.yrot = yrot;
	camera->input.zrot = zrot;
}

void vis_set_camera_zoom(struct camera *camera, float zoom)
{
	camera->input.zoom = zoom;
}

// Moves the camera by a number of pixels at Z=0 in each dimension.
void vis_move_camera(struct camera *camera, int x, int y, int yspan)
{
	float mult = camera->input.yspan / gl_win.height * powf(FOV_OFFSET, camera->input.zoom);

	vis_set_camera_pos(
			camera,
			camera->input.xtrans + x * mult,
			camera->input.ytrans + y * mult,
			camera->input.yspan + yspan * mult
			);
}

// Direct rotation increment
void vis_rotate_camera(struct camera *camera, int xr, int yr, int zr)
{
	camera->input.xrot += xr * ROT_OFFSET;
	camera->input.yrot += yr * ROT_OFFSET;
	camera->input.zrot += zr * ROT_OFFSET;
}

// Rotational velocity increment
void vis_spin_camera(struct camera *camera, int xrv, int yrv, int zrv)
{
	camera->input.xrv += xrv * ROT_OFFSET;
	camera->input.yrv += yrv * ROT_OFFSET;
	camera->input.zrv += zrv * ROT_OFFSET;
}

// Rotational velocity direct set
void vis_set_camera_spin(struct camera *camera, int xrv, int yrv, int zrv)
{
	camera->input.xrv = xrv * ROT_OFFSET;
	camera->input.yrv = yrv * ROT_OFFSET;
	camera->input.zrv = zrv * ROT_OFFSET;
}

// Scale increment
void vis_scale_camera(struct camera *camera, int xs, int ys, int zs)
{
	camera->input.xscale *= powf(SCALE_OFFSET, xs);
	camera->input.yscale *= powf(SCALE_OFFSET, ys);
	camera->input.zscale *= powf(SCALE_OFFSET, zs);
}

// FOV zoom increment
// If preserve_scale is nonzero, then the fov will change to keep the plane at
// Z=0 the same size on screen (see vis_set_camera_fov()).
void vis_zoom_camera(struct camera *camera, int increments)
{
	camera->input.zoom += increments * ZOOM_OFFSET;
}

void vis_bump_fov(struct camera *camera, int increments)
{
	camera->input.fov *= powf(FOV_OFFSET, increments);
}

void vis_update_camera(struct camera *camera)
{
	float overage = 0;
	size_t i;

	camera->input.xrot = vis_clamp_angle(camera->input.xrot, &overage);
	if (overage != 0) {
		for(i = 0; i < CAM_BUF_SIZE; i++) {
			camera->buffer[i].xrot -= overage;
		}
		camera->sum.xrot -= overage * CAM_BUF_SIZE;
	}

	camera->input.yrot = vis_clamp_angle(camera->input.yrot, &overage);
	if (overage != 0) {
		for(i = 0; i < CAM_BUF_SIZE; i++) {
			camera->buffer[i].yrot -= overage;
		}
		camera->sum.yrot -= overage * CAM_BUF_SIZE;
	}

	camera->input.zrot = vis_clamp_angle(camera->input.zrot, &overage);
	if (overage != 0) {
		for(i = 0; i < CAM_BUF_SIZE; i++) {
			camera->buffer[i].zrot -= overage;
		}
		camera->sum.zrot -= overage * CAM_BUF_SIZE;
	}

	camera->sum.xtrans -= camera->buffer[camera->buf_ptr].xtrans;
	camera->sum.ytrans -= camera->buffer[camera->buf_ptr].ytrans;
	camera->sum.yspan -= camera->buffer[camera->buf_ptr].yspan;
	camera->sum.xscale -= camera->buffer[camera->buf_ptr].xscale;
	camera->sum.yscale -= camera->buffer[camera->buf_ptr].yscale;
	camera->sum.zscale -= camera->buffer[camera->buf_ptr].zscale;
	camera->sum.xrot -= camera->buffer[camera->buf_ptr].xrot;
	camera->sum.yrot -= camera->buffer[camera->buf_ptr].yrot;
	camera->sum.zrot -= camera->buffer[camera->buf_ptr].zrot;
	camera->sum.xrv -= camera->buffer[camera->buf_ptr].xrv;
	camera->sum.yrv -= camera->buffer[camera->buf_ptr].yrv;
	camera->sum.zrv -= camera->buffer[camera->buf_ptr].zrv;
	camera->sum.fov -= camera->buffer[camera->buf_ptr].fov;
	camera->sum.zoom -= camera->buffer[camera->buf_ptr].zoom;

	camera->buffer[camera->buf_ptr] = camera->input;

	camera->sum.xtrans += camera->input.xtrans;
	camera->sum.ytrans += camera->input.ytrans;
	camera->sum.yspan += camera->input.yspan;
	camera->sum.xscale += camera->input.xscale;
	camera->sum.yscale += camera->input.yscale;
	camera->sum.zscale += camera->input.zscale;
	camera->sum.xrot += camera->input.xrot;
	camera->sum.yrot += camera->input.yrot;
	camera->sum.zrot += camera->input.zrot;
	camera->sum.xrv += camera->input.xrv;
	camera->sum.yrv += camera->input.yrv;
	camera->sum.zrv += camera->input.zrv;
	camera->sum.fov += camera->input.fov;
	camera->sum.zoom += camera->input.zoom;

	camera->buf_ptr++;
	if (camera->buf_ptr >= ARRAY_SIZE(camera->buffer)) {
		camera->buf_ptr = 0;
	}

	camera->input.xrot += camera->sum.xrv / CAM_BUF_SIZE;
	camera->input.yrot += camera->sum.yrv / CAM_BUF_SIZE;
	camera->input.zrot += camera->sum.zrv / CAM_BUF_SIZE;
}

// Applies the current smoothed output state of the given camera to the GL
// projection matrix, after pushing the original projection and model view
// matrices.
void vis_apply_camera(struct camera *camera, int apply_zoom, int apply_scale, int apply_rotation, int apply_translation)
{
	float zoom = powf(FOV_OFFSET, camera->sum.zoom / CAM_BUF_SIZE);
	float fov_base = camera->sum.fov / CAM_BUF_SIZE;
	float fov_trans = -(camera->sum.yspan / CAM_BUF_SIZE) / (2.0 * tanf(fov_base * M_PI / 360.0));
	float fov = fov_base * (apply_zoom ? zoom : 1);
	float zplane = -fov_trans;

	// I really wish I had iteration over structs to add/multiply/compare all struct values
	if (fov_base != camera->input.fov || camera->sum.zoom / CAM_BUF_SIZE != camera->input.zoom) {
		DEBUG_OUT("\n\n\nIN\nfov=%f, zoom=%f\nx=%f, y=%f, z=%f\nxr=%f, yr=%f, zr=%f\nxs=%f, ys=%f, zs=%f\nxrv=%f, yrv=%f, zrv=%f\n\n\n\n",
				camera->input.fov, camera->input.zoom,
				camera->input.xtrans, camera->input.ytrans, camera->input.yspan,
				camera->input.xrot, camera->input.yrot, camera->input.zrot,
				camera->input.xscale, camera->input.yscale, camera->input.zscale,
				camera->input.xrv, camera->input.yrv, camera->input.zrv
			);

		DEBUG_OUT("\n\n\nSUM\nfov=%f,zoom=%f\nx=%f, y=%f, z=%f\nxr=%f, yr=%f, zr=%f\nxs=%f, ys=%f, zs=%f\nxrv=%f, yrv=%f, zrv=%f\n\n\n\n",
				camera->sum.fov, camera->sum.zoom,
				camera->sum.xtrans, camera->sum.ytrans, camera->sum.yspan,
				camera->sum.xrot, camera->sum.yrot, camera->sum.zrot,
				camera->sum.xscale, camera->sum.yscale, camera->sum.zscale,
				camera->sum.xrv, camera->sum.yrv, camera->sum.zrv
			);

		DEBUG_OUT("\n\n\nOUT\nfov_base=%f, fovtrans=%f, zoom=%f, zoom_mul=%f, fov=%f, zplane=%f\nx=%f, y=%f, z=%f\nxr=%f, yr=%f, zr=%f\nxs=%f, ys=%f, zs=%f\nxrv=%f, yrv=%f, zrv=%f\n\n\n\n",
				fov_base, fov_trans, camera->sum.zoom / CAM_BUF_SIZE, zoom, fov, zplane,
				camera->sum.xtrans / CAM_BUF_SIZE, camera->sum.ytrans / CAM_BUF_SIZE, camera->sum.yspan / CAM_BUF_SIZE,
				camera->sum.xrot / CAM_BUF_SIZE, camera->sum.yrot / CAM_BUF_SIZE, camera->sum.zrot / CAM_BUF_SIZE,
				camera->sum.xscale / CAM_BUF_SIZE, camera->sum.yscale / CAM_BUF_SIZE, camera->sum.zscale / CAM_BUF_SIZE,
				camera->sum.xrv / CAM_BUF_SIZE, camera->sum.yrv / CAM_BUF_SIZE, camera->sum.zrv / CAM_BUF_SIZE
			);
	}

	glMatrixMode(GL_PROJECTION);
	glPushMatrix();
	glLoadIdentity();

	gluPerspective(fov, gl_win.aspect, MAX_NUM(0.1, zplane - 10), zplane + 20);

	glMatrixMode(GL_MODELVIEW);
	glPushMatrix();
	glLoadIdentity();

	if (apply_translation) {
		glTranslatef(camera->sum.xtrans / CAM_BUF_SIZE, camera->sum.ytrans / CAM_BUF_SIZE, -zplane);
	} else {
		glTranslatef(0, 0, -zplane);
	}

	if (apply_rotation) {
		glRotatef(camera->sum.xrot / CAM_BUF_SIZE, 1, 0, 0);
		glRotatef(camera->sum.yrot / CAM_BUF_SIZE, 0, 1, 0);
		glRotatef(camera->sum.zrot / CAM_BUF_SIZE, 0, 0, 1);
	}

	if (apply_scale) {
		glScalef(camera->sum.xscale / CAM_BUF_SIZE, camera->sum.yscale / CAM_BUF_SIZE, camera->sum.zscale / CAM_BUF_SIZE);
	}
}

// Used for drawing labels
void vis_unapply_scalerot(struct camera *camera, int scale, int rot)
{
	if (scale) {
		glScalef(CAM_BUF_SIZE / camera->sum.xscale, CAM_BUF_SIZE / camera->sum.yscale, CAM_BUF_SIZE / camera->sum.zscale);
	}

	if (rot) {
		glRotatef(-camera->sum.zrot / CAM_BUF_SIZE, 0, 0, 1);
		glRotatef(-camera->sum.yrot / CAM_BUF_SIZE, 0, 1, 0);
		glRotatef(-camera->sum.xrot / CAM_BUF_SIZE, 1, 0, 0);
	}
}

// Logs the camera state to stderr.
void vis_log_camera_state(struct camera_state *camera)
{
	PRINT_OUT("Camera state:\n\tfov=%f, zoom=%f\n\tx=%f, y=%f, z=%f\n\txr=%f, yr=%f, zr=%f\n\txs=%f, ys=%f, zs=%f\n\txrv=%f, yrv=%f, zrv=%f\n",
			camera->fov, camera->zoom,
			camera->xtrans, camera->ytrans, camera->yspan,
			camera->xrot, camera->yrot, camera->zrot,
			camera->xscale, camera->yscale, camera->zscale,
			camera->xrv, camera->yrv, camera->zrv
		);
}
