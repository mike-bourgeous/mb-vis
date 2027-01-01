// record.c - functions to help draw.c save the display to disk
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

#include "glhtui.h"

// It would be nice not to use global variables, but the whole app already uses
// them everywhere, they avoid pointer indirection, and this isn't a library,
// so...  Meh.
int recording_active = 0;
static enum {
	RECORDING_DISABLED = 0,
	RECORDING_ACTIVE,
	RECORDING_DRAINING,
} recording_state;

static GLuint pbos[8];
static ssize_t read_pbo;
static ssize_t write_pbo;

static struct timespec rec_start;
static struct timespec last_log;
static size_t read_frames = 0;
static size_t saved_frames = 0;

static size_t pix_bytes;
static enum recording_format active_fmt;
static char *png_base;
static int output_fd = -1; // Only for RECORD_RAW

// For RECORD_PNGS, name is the base filename for PNG files, which will have a
// numeric sequence appended.
// For RECORD_RAW, name is the complete path of a named fifo to stream data
// into, or a filename to which raw frames will be streamed.
void start_recording(enum recording_format fmt, const char *name)
{
	if (recording_active) {
		WARNING_OUT("Recording is already active.  Cannot start recording.\n");
		return;
	}

	INFO_OUT("Starting recording\n");

	if (CHECK_NULL(name)) {
		return;
	}

	clock_gettime(CLOCK_MONOTONIC, &rec_start);
	clock_gettime(CLOCK_MONOTONIC, &last_log);

	if (fmt == RECORD_RAW) {
		int oflags = O_CREAT | O_CLOEXEC;

		struct stat statbuf;
		if (stat(name, &statbuf) && errno != ENOENT) {
			ERRNO_OUT("Couldn't get info about output file %s", name);
			goto error;
		}
		if (errno == ENOENT) {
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
			goto error;
		}

		output_fd = open(name, oflags, S_IRUSR | S_IWUSR);
		if (output_fd == -1) {
			ERRNO_OUT("Error opening %s for recording\n", name);
		}
	} else if (fmt == RECORD_PNGS) {
		if (strlen(name) > 500) {
			ERROR_OUT("PNG base name is too long\n");
			return;
		}
		if (strchr(name, '/') || strchr(name, '\\')) {
			ERROR_OUT("PNG base name should not contain slash or backslash characters\n");
			return;
		}

		if (CHECK_NULL(png_base = nl_strdup(name))) {
			ERRNO_OUT("Error copying output name for recording");
			goto error;
		}

		INFO_OUT("Recording to PNGs starting with /tmp/%s\n", png_base);
	} else {
		ERROR_OUT("Invalid recording format %d\n", (int)fmt);
		goto error;
	}

	active_fmt = fmt;
	recording_active = 1;
	recording_state = RECORDING_ACTIVE;

	// Delay reading until all pbos have been written, using negative index
	read_pbo = -ARRAY_SIZE(pbos) + 1;
	write_pbo = 0;

	read_frames = 0;
	saved_frames = 0;

	disable_resizing();

	pix_bytes = xres * yres * 4;

	glGenBuffers(ARRAY_SIZE(pbos), pbos);
	for(size_t i = 0; i < ARRAY_SIZE(pbos); i++) {
		glBindBuffer(GL_PIXEL_PACK_BUFFER, pbos[i]);
		glBufferData(GL_PIXEL_PACK_BUFFER, pix_bytes, NULL, GL_STATIC_READ);
	}
	glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);

	check_gl_errors("Start recording");

	return;

error:
	if (output_fd >= 0) {
		close(output_fd);
		output_fd = -1;
	}
	if (png_base != NULL) {
		free(png_base);
		png_base = NULL;
	}
}

static void draining_finished(void)
{
	recording_state = RECORDING_DISABLED;
	recording_active = 0;

	if (png_base != NULL) {
		free(png_base);
		png_base = NULL;
	}

	if (output_fd >= 0) {
		close(output_fd);
		output_fd = -1;
	}

	read_pbo = 0;
	write_pbo = 0;

	glDeleteBuffers(ARRAY_SIZE(pbos), pbos);
	memset(pbos, 0, sizeof(pbos));

	enable_resizing();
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

			if (active_fmt == RECORD_PNGS) {
				char pngname[1024];
				snprintf(pngname, sizeof(pngname), "/tmp/%s.%08zu.png", png_base, saved_frames);
				DEBUG_OUT("Saving %s\n", pngname);
				if (glhtui_write_png(pngname, xres, yres, 1, buf)) {
					ERROR_OUT("Error saving PNG %s\n", pngname);
					goto error;
				}
			} else {
				// nl_write_stream handles short writes
				if (nl_write_stream(output_fd, &(struct nl_raw_data){.size = pix_bytes, .data = buf})) {
					ERROR_OUT("Error writing to raw output destination\n");
					goto error;
				}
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
void record_next_frame(void)
{
	if (!recording_active) {
		WARNING_OUT("Recording is not active; cannot save next frame.\n");
		return;
	}

	if(recording_state == RECORDING_ACTIVE) {
		read_frames++;

		if (read_frames % 30 == 0) {
			struct timespec now;
			clock_gettime(CLOCK_MONOTONIC, &now);

			double elapsed = nl_timespec_to_double(nl_sub_timespec(now, last_log));
			double fps = 30.0 / elapsed;
			double total_elapsed = nl_timespec_to_double(nl_sub_timespec(now, rec_start));
			double total_fps = read_frames / total_elapsed;

			last_log = now;

			INFO_OUT("Frame %zu (saved %zu): %.2f seconds, %.3f total fps, %.3f recent fps: Queuing PBO %zd for pixel transfer\n", read_frames, saved_frames, total_elapsed, total_fps, fps, write_pbo);
			fflush(stdout);
		}

		// Tell GL to write to the current write PBO
		glReadBuffer(capture_buffer);
		glBindBuffer(GL_PIXEL_PACK_BUFFER, pbos[write_pbo]);
		glReadPixels(0, 0, xres, yres, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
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
	if (!recording_active) {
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
