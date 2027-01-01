// record.c - functions to save the display to disk, from glhtui
//
// References used:
// https://tronche.com/gui/x/xlib/events/structure-control/configure.html
// https://stackoverflow.com/questions/5557933/disable-resize-of-an-x11-window
// https://community.khronos.org/t/pbo-glreadpixels-not-so-fast/55783/12
// https://www.khronos.org/registry/OpenGL/extensions/ARB/ARB_pixel_buffer_object.txt
// https://www.roxlu.com/2014/048/fast-pixel-transfers-with-pixel-buffer-objects
// https://www.khronos.org/opengl/wiki/Pixel_Buffer_Object
// https://video.stackexchange.com/questions/25917/ffmpeg-encode-variable-input-framerate/25953#25953
// https://stackoverflow.com/questions/11260930/ffmpeg-splitting-rgb-and-alpha-channels-using-filter
// https://stackoverflow.com/questions/49862610/opengl-to-ffmpeg-encode (TODO: use this to encode directly on GPU?)
// https://github.com/NVIDIA/NvPipe (TODO: use this as reference to encode directly on GPU?)

#include <errno.h>
#include <fcntl.h>
#include <png.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "fast_gl.h"
#include "nlutils.h"

static enum {
	RECORDING_DISABLED = 0,
	RECORDING_ACTIVE,
	RECORDING_DRAINING,
} recording_state = RECORDING_DISABLED;

static GLuint pbos[8];
static ssize_t read_pbo;
static ssize_t write_pbo;

static struct timespec rec_start;
static struct timespec last_log;
static size_t read_frames = 0;
static size_t saved_frames = 0;

static size_t pix_bytes;
static int output_fd = -1;

static int save_png; // Negative to save every frame, positive to save one frame

static double elapsed_seconds(struct timespec start, struct timespec end)
{
	return (end.tv_sec - start.tv_sec) + (end.tv_nsec - start.tv_nsec) * 1e-9;
}

int recording_active(void)
{
	return recording_state != RECORDING_DISABLED;
}

// Starts recording raw frames to a file or a fifo with the given name.  Frames
// are BGRA, with the bottom row first, e.g. for ffmpeg:
//     -f rawvideo -pixel_format bgra -video_size WxH -framerate R -i name -vf vflip
void start_recording(const char *name)
{
	if (recording_active()) {
		WARNING_OUT("Recording is already active.  Cannot start recording.\n");
		return;
	}

	if (CHECK_NULL(name)) {
		return;
	}

	int oflags = O_CREAT | O_CLOEXEC;
	struct stat statbuf;
	if (stat(name, &statbuf)) {
		if (errno != ENOENT) {
			ERRNO_OUT("Couldn't get info about output file %s", name);
			return;
		}

		INFO_OUT("Recording to a new file '%s'\n", name);
		oflags |= O_WRONLY;
	} else if (S_ISFIFO(statbuf.st_mode)) {
		INFO_OUT("Recording to fifo '%s'\n", name);
		oflags |= O_SYNC | O_RDWR;
	} else if (S_ISREG(statbuf.st_mode)) {
		INFO_OUT("Recording to existing file '%s'\n", name);
		oflags |= O_TRUNC | O_WRONLY;
	} else {
		ERROR_OUT("Output file is neither a file nor a fifo\n");
		return;
	}

	output_fd = open(name, oflags, S_IRUSR | S_IWUSR);
	if (output_fd == -1) {
		ERRNO_OUT("Error opening %s for recording", name);
		return;
	}

	INFO_OUT("Frames are %dx%d BGRA at %.4fHz\n", gl_win.width, gl_win.height, gl_win.refresh);

	clock_gettime(CLOCK_MONOTONIC, &rec_start);
	last_log = rec_start;

	recording_state = RECORDING_ACTIVE;

	// Delay reading until all pbos have been written, using negative index
	read_pbo = 1 - (ssize_t)ARRAY_SIZE(pbos);
	write_pbo = 0;

	read_frames = 0;
	saved_frames = 0;

	window_disable_resizing();

	pix_bytes = (size_t)gl_win.width * gl_win.height * 4;

	glGenBuffers(ARRAY_SIZE(pbos), pbos);
	for(size_t i = 0; i < ARRAY_SIZE(pbos); i++) {
		glBindBuffer(GL_PIXEL_PACK_BUFFER, pbos[i]);
		glBufferData(GL_PIXEL_PACK_BUFFER, pix_bytes, NULL, GL_STATIC_READ);
	}
	glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);

	check_gl_errors("Start recording");
}

static void draining_finished(void)
{
	recording_state = RECORDING_DISABLED;

	if (output_fd >= 0) {
		close(output_fd);
		output_fd = -1;
	}

	read_pbo = 0;
	write_pbo = 0;

	glDeleteBuffers(ARRAY_SIZE(pbos), pbos);
	memset(pbos, 0, sizeof(pbos));

	window_enable_resizing();
}

// Returns 0 on success, -1 on error.
static int write_all(int fd, const char *data, size_t size)
{
	while (size > 0) {
		ssize_t ret = write(fd, data, size);

		if (ret < 0 && errno == EINTR) {
			continue;
		}
		if (ret <= 0) {
			return -1;
		}

		data += ret;
		size -= ret;
	}

	return 0;
}

// Used during recording and at the end of recording to drain the circular PBO
// buffer.
static void save_frame(void)
{
	// Read data from the current read PBO
	if (read_pbo >= 0) {
		DEBUG_OUT("Frame %zu (saved %zu): Saving PBO %zd to the recording\n", read_frames, saved_frames, read_pbo);
		glBindBuffer(GL_PIXEL_PACK_BUFFER, pbos[read_pbo]);

		void *buf = glMapBuffer(GL_PIXEL_PACK_BUFFER, GL_READ_ONLY);
		if (buf == NULL) {
			check_gl_errors("Error mapping PBO for recording");
		} else {
			saved_frames++;

			if (write_all(output_fd, buf, pix_bytes)) {
				ERRNO_OUT("Error writing to raw output destination");
				goto error;
			}

			glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
		}

		glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
	}

	read_pbo++;
	if (read_pbo >= (ssize_t)ARRAY_SIZE(pbos)) {
		read_pbo = 0;
	}

	if (recording_state == RECORDING_DRAINING && read_pbo == write_pbo) {
		draining_finished();
	}

	return;

error:
	glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
	glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
	end_recording();
}

// Queues one frame for reading, and if the PBO queue is full, saves one frame
// to the recording
static void record_next_frame(void)
{
	if (!recording_active()) {
		WARNING_OUT("Recording is not active; cannot save next frame.\n");
		return;
	}

	if(recording_state == RECORDING_ACTIVE) {
		read_frames++;

		if (read_frames % 30 == 0) {
			struct timespec now;
			clock_gettime(CLOCK_MONOTONIC, &now);

			double elapsed = elapsed_seconds(last_log, now);
			double fps = 30.0 / elapsed;
			double total_elapsed = elapsed_seconds(rec_start, now);
			double total_fps = read_frames / total_elapsed;

			last_log = now;

			INFO_OUT("Frame %zu (saved %zu): %.2f seconds, %.3f total fps, %.3f recent fps: Queuing PBO %zd for pixel transfer\n", read_frames, saved_frames, total_elapsed, total_fps, fps, write_pbo);
		}

		// Tell GL to write to the current write PBO
		glReadBuffer(GL_BACK);
		glBindBuffer(GL_PIXEL_PACK_BUFFER, pbos[write_pbo]);
		glReadPixels(0, 0, gl_win.width, gl_win.height, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
		glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);

		write_pbo++;
		if (write_pbo >= (ssize_t)ARRAY_SIZE(pbos)) {
			write_pbo = 0;
		}
	}

	save_frame();
}

void end_recording(void)
{
	if (!recording_active()) {
		WARNING_OUT("Recording is not active; cannot end recording.\n");
		return;
	}

	INFO_OUT("Ending recording\n");

	// Stop now if we are already trying to stop and get called again
	if (recording_state == RECORDING_DRAINING) {
		draining_finished();
		return;
	}

	recording_state = RECORDING_DRAINING;

	// Start draining any written PBOs immediately (set to -1 so that if
	// there were no frames written we don't save anything)
	if(read_pbo < 0) {
		read_pbo = -1;
	}
}

// Ends any active recording, and saves all of its remaining frames.
void finish_recording(void)
{
	if (recording_state == RECORDING_ACTIVE) {
		end_recording();
	}

	while (recording_active()) {
		record_next_frame();
	}

	save_png = 0;
}

// Saves a PNG image of the next frame to /tmp.
void save_next_png(void)
{
	if (save_png == 0) {
		save_png = 1;
	}
}

// Starts or stops saving a PNG image of every frame to /tmp.
void toggle_png_frames(void)
{
	save_png = -!save_png;
}

static void write_png(void)
{
	struct timespec now;
	struct tm tm;
	char date[32];
	char name[128];

	clock_gettime(CLOCK_REALTIME, &now);
	localtime_r(&now.tv_sec, &tm);
	strftime(date, sizeof(date), "%Y%m%d-%H%M%S", &tm);
	snprintf(name, sizeof(name), "/tmp/mb-vis.%s.%06ld.png", date, now.tv_nsec / 1000);

	int stride = gl_win.width * 3;
	unsigned char *pixels = malloc((size_t)stride * gl_win.height);
	if (pixels == NULL) {
		ERRNO_OUT("Error allocating memory for a PNG image");
		return;
	}

	glPushClientAttrib(GL_CLIENT_PIXEL_STORE_BIT);
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glReadBuffer(GL_BACK);
	glReadPixels(0, 0, gl_win.width, gl_win.height, GL_RGB, GL_UNSIGNED_BYTE, pixels);
	glPopClientAttrib();

	png_image image = {
		.version = PNG_IMAGE_VERSION,
		.width = gl_win.width,
		.height = gl_win.height,
		.format = PNG_FORMAT_RGB,
	};

	// The stride is negative because OpenGL's first row is at the bottom
	if (png_image_write_to_file(&image, name, 0, pixels, -stride, NULL)) {
		INFO_OUT("Saved %s\n", name);
	} else {
		ERROR_OUT("Error saving %s: %s\n", name, image.message);
	}

	free(pixels);
}

// Saves the frame that was just drawn, if it should be recorded.  Call this
// before swapping buffers.
void capture_frame(void)
{
	// First, because the window's size can change when a recording ends
	if (save_png) {
		write_png();

		if (save_png > 0) {
			save_png = 0;
		}
	}

	if (recording_active()) {
		record_next_frame();
	}
}
