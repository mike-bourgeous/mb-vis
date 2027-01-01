/* freetype.c - functions for drawing text using textures created from fonts, from glhtui */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <ft2build.h>
#include FT_FREETYPE_H

#include "fast_gl.h"
#include "freetype.h"
#include "nlutils.h"

// These character replacements allow us to use an unwanted 8-bit character
// value (such as unused parts of the control character ranges) to access any
// Unicode codepoint.
// TODO: support Unicode instead of making 8-bit => 32-bit replacements
static const uint32_t replacements[] = {
	['\t'] = ' ', // Use empty space for the tab character
	['\r'] = ' ', // Use empty space for carriage return (treated as newline)
	['-'] = 0x2212, // Replace hyphen/minus with mathematical minus
	['\b'] = ' ', // Replace backspace with empty space (shifts left without erasing)
	[0x80] = 0x2588, // Replace upper control codes with horizontal bar graph characters - full block
	[0x81] = 0x2589, // left 7/8ths
	[0x82] = 0x258a, // left 3/4ths
	[0x83] = 0x258b, // left 5/8ths
	[0x84] = 0x258c, // left 1/2
	[0x85] = 0x258d, // left 3/8ths
	[0x86] = 0x258e, // left 1/4th
	[0x87] = 0x258f, // left 1/8th
	[0x88] = ' ',    // width-adjusted space to match width of block bar graph characters
	[0x89] = 0x2699, // gear
	[0x8a] = 0x25f7, // circle with upper right quadrant
	[0x8b] = 0x270e, // pencil dingbat
	[0x8c] = 0x25fe, // medium square (playback stop symbol)
	[0x8d] = 0x25b8, // right-pointing triangle (playback start symbol)
	[0x8e] = 0x2263, // four-bar equals sign / strictly equivalent to (using to represent a menu or list)
	[0x90] = 0x22d9, // triple greater than
	[0x91] = 0x0394, // Replace "private use one" with Greek capital delta
	[0x92] = 0x2220, // Replace "private use two" with symbol for complex number angle
	[0x93] = 0x2193, // downward arrow
	[0x94] = 0x21ca, // two downward arrows
	[0x95] = 0x2191, // upward arrow
	[0x96] = 0x2194, // left/right arrow
	[0x98] = ' ',    // Replace "start of string" with a zero-width space (width forced later) to allow leading spaces in text
	[0xa0] = 0x2006, // Replace non-breaking space with thin space
	[0xa1] = 0x266d, // Replace inverted exclamation with musical flat
	[0xa2] = 0x266e, // Replace cent symbol with musical natural
	[0xa3] = 0x266f, // Replace pound symbol with musical sharp
	[0xa4] = 0x266a, // Replace currency sign with a musical eighth note
	[0xa6] = 0x2688, // Replace broken vertical bar with an icon representing an audio control
	[0xb7] = 0x2219, // Replace Latin-1 multiplication dot with a bigger dot
	[0xff] = 0x2026, // Replace Latin-1 y-with-diaresis with ellipsis
};

// Returns the lowest power of two that is at least n.
static int next_power_of_two(int n)
{
	int p = 1;

	while (p < n) {
		p *= 2;
	}

	return p;
}

// Renders one character to a texture, and creates a display list to draw it.
// Returns 0 on success, -1 on error.
static int render_glyph(FT_Face face, unsigned char character, int pxheight, glhtui_glyph *glyph)
{
	uint32_t c32 = character;
	if (c32 < ARRAY_SIZE(replacements) && replacements[c32] > 0) {
		c32 = replacements[c32];
	}

	int error = FT_Load_Char(face, c32, FT_LOAD_RENDER);
	if (error) {
		ERROR_OUT("Error %d rendering character 0x%02x\n", error, (unsigned int)character);
		return -1;
	}

	FT_GlyphSlot slot = face->glyph;
	FT_Bitmap *bitmap = &slot->bitmap;
	if (bitmap->rows > 0 && bitmap->pixel_mode != FT_PIXEL_MODE_GRAY) {
		ERROR_OUT("Unsupported freetype pixel mode 0x%x\n", bitmap->pixel_mode);
		return -1;
	}

	// TODO: use ascender
	int descender = FT_MulFix(face->descender, face->size->metrics.x_scale) / 64;
	int w = slot->advance.x / 64;
	int h = pxheight + abs(descender);
	int tex_w = next_power_of_two(w);
	int tex_h = next_power_of_two(h);

	// Brightness and alpha for each pixel.  Pixels outside of the character's
	// bitmap stay black, as in glhtui, so filtering darkens the edges of
	// letters a little, which makes them look sharper.
	unsigned char *pixels = calloc((size_t)tex_w * tex_h, 2);
	if (pixels == NULL) {
		ERRNO_OUT("Error allocating memory for character 0x%02x", (unsigned int)character);
		return -1;
	}

	for (int row = 0; row < (int)bitmap->rows; row++) {
		int y = pxheight - slot->bitmap_top + row;
		if (y < 0 || y >= tex_h) {
			continue;
		}

		for (int col = 0; col < (int)bitmap->width; col++) {
			int x = slot->bitmap_left + col;
			if (x >= 0 && x < tex_w) {
				unsigned char *pixel = &pixels[(y * tex_w + x) * 2];
				pixel[0] = 255;
				pixel[1] = bitmap->buffer[row * bitmap->pitch + col];
			}
		}
	}

	glGenTextures(1, &glyph->texture);
	glBindTexture(GL_TEXTURE_2D, glyph->texture);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);

	glPushClientAttrib(GL_CLIENT_PIXEL_STORE_BIT);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE8_ALPHA8, tex_w, tex_h, 0, GL_LUMINANCE_ALPHA, GL_UNSIGNED_BYTE, pixels);
	glPopClientAttrib();

	free(pixels);

	// FIXME: consistent pixel size regardless of window resizing
	glyph->width = 2.0 * w / gl_win.height;
	glyph->height = 2.0 * h / gl_win.height;

	float u = (float)w / tex_w;
	float v = (float)h / tex_h;

	glyph->dl = glGenLists(1);
	glNewList(glyph->dl, GL_COMPILE);
	glBindTexture(GL_TEXTURE_2D, glyph->texture);
	glBegin(GL_QUADS);
	{
		glTexCoord2f(0.0, v);
		glVertex2f(0, 0);
		glTexCoord2f(0.0, 0.0);
		glVertex2f(0, glyph->height);
		glTexCoord2f(u, 0.0);
		glVertex2f(glyph->width, glyph->height);
		glTexCoord2f(u, v);
		glVertex2f(glyph->width, 0);
	}
	glEnd();
	glEndList();

	return 0;
}

// Opens a font with the given size.  Returns 0 on success, or a FreeType error
// code.  The library and face must be cleaned up by the caller even if there
// was an error (FT_Done_FreeType also cleans up the face).
static int open_font(const char *fontfilename, int pxheight, FT_Library *library, FT_Face *face)
{
	int error = FT_Init_FreeType(library);

	if (!error) {
		error = FT_New_Face(*library, fontfilename, 0, face);
	}
	if (!error) {
		error = FT_Select_Charmap(*face, FT_ENCODING_UNICODE);
	}
	if (!error) {
		error = FT_Set_Pixel_Sizes(*face, 0, pxheight);
	}

	return error;
}

// Renders every ASCII and Latin-1 character (or its replacement).  Returns NULL
// on error.  Use delete_glyphset() to free the result.
glhtui_glyphset *render_glyphset(const char *fontfilename, int pxheight)
{
	FT_Library library = NULL;
	FT_Face face = NULL;

	INFO_OUT("Rendering font %s at %dpx\n", fontfilename, pxheight);

	int error = open_font(fontfilename, pxheight, &library, &face);
	if (error) {
		ERROR_OUT("Error %d opening font %s\n", error, fontfilename);
		FT_Done_FreeType(library);
		return NULL;
	}

	glhtui_glyphset *glyphset = calloc(1, sizeof(glhtui_glyphset));
	if (glyphset == NULL) {
		ERRNO_OUT("Error allocating glyphset");
		FT_Done_FreeType(library);
		return NULL;
	}

	glyphset->pxheight = pxheight;

	for (int i = 1; i <= 255; i++) {
		render_glyph(face, i, pxheight, &glyphset->glyphs[i]);
		glyphset->heightmax = MAX_NUM(glyphset->heightmax, glyphset->glyphs[i].height);
	}

	FT_Done_FreeType(library);

	// Make the minus the same width as the plus (also see character
	// replacements).  TODO: support Unicode
	float w = MAX_NUM(glyphset->glyphs['-'].width, glyphset->glyphs['+'].width);
	glyphset->glyphs['-'].width = w;
	glyphset->glyphs['+'].width = w;

	// Make sure the non-breaking space is thin, even in a monospaced font
	// (see character replacement)
	if (glyphset->glyphs[0xa0].width == glyphset->glyphs[' '].width) {
		glyphset->glyphs[0xa0].width = glyphset->glyphs[' '].width / 2;
	}

	// Make sure the start-of-text character has zero width, even in a monospaced font
	glyphset->glyphs[0x98].width = 0;

	// Set character 0x88 (custom bar graph spacer) width to the same as
	// character 0x80 (bar graph full-width block)
	glyphset->glyphs[0x88].width = glyphset->glyphs[0x80].width;

	return glyphset;
}

// Frees a glyphset and its textures.  A NULL glyphset is ignored.
void delete_glyphset(glhtui_glyphset *glyphset)
{
	if (glyphset == NULL) {
		return;
	}

	for (int i = 1; i <= 255; i++) {
		glDeleteLists(glyphset->glyphs[i].dl, 1);
		glDeleteTextures(1, &glyphset->glyphs[i].texture);
	}

	free(glyphset);
}

// TODO: Allow specifying the tabstop either as a parameter or using an escape sequence
static const float DEFAULT_TABSTOP = 4.5;

/* Calculates the OpenGL screen space bounding box of a string */
// TODO: merge text cursor code with draw_glyphset_string so text logic cannot diverge
int compute_glyphset_string_bbox(char *text, glhtui_glyphset *glyphset, glhtui_escape_mode escape_mode, float *width, float *height)
{
	float w, h; /* Discarded variables to allow the caller to ignore width or height */
	
	/* Validate parameters */
	if(CHECK_NULL(text) || CHECK_NULL(glyphset)) {
		if(width != NULL) {
			*width = 0.0;
		}
		if(height != NULL) {
			*height = 0.0;
		}
		return -1;
	}

	/* Fill in dummy variables if the caller doesn't want width or height */
	w = 0.0;
	h = 0.0;
	if(width == NULL) {
		width = &w;
	}
	if(height == NULL) {
		height = &h;
	}
	*width = 0.0;
	*height = 0.0;
	
	float tabstop = glyphset->glyphs['0'].width * DEFAULT_TABSTOP;

	// TODO: deduplicate this loop with drawing
	float pen_x = 0;
	float max_x = 0;
	size_t length = strlen(text);
	for (size_t i = 0; i < length; i++) {
		unsigned int c = ((unsigned char *)text)[i];

		if (c == 0x1b && (escape_mode <= FILTER_COLORS)) {
			// Parse an ANSI color escape sequence and skip it
			struct nl_term_state ts = NL_TERM_STATE_INITIALIZER;
			int ret = nl_term_parse_ansi_color(text + i, &ts);
			if (ret > 0) {
				i += ret - 1;
				continue;
			} else {
				ERROR_OUT("Escape parsing returned %d for \\e%s\n", ret, text + i + 1);
			}
		}

		if(*height < glyphset->glyphs[c].height) {
			*height = glyphset->glyphs[c].height;
		}

		switch (c) {
			case '\t':
				pen_x = tabstop * (floorf(pen_x / tabstop) + 1);
				break;

			case '\r':
				pen_x = 0;
				*height += 1.05 * glyphset->heightmax;
				break;

			case '\b':
				if (pen_x > 0 && i > 0) {
					unsigned int c2 = ((unsigned char *)text)[i - 1];
					pen_x -= glyphset->glyphs[c2].width;
				}
				break;

			default:
				pen_x += glyphset->glyphs[c].width;
				break;
		}

		max_x = MAX_NUM(pen_x, max_x);
	}

	*width = max_x;

	return 0;
}

int draw_glyphset_string(char *text, glhtui_glyphset *glyphset, glhtui_halign halign, glhtui_valign valign, glhtui_escape_mode escape_mode, float x, float y, float z, float r, float g, float b, float a)
{
	float xmin, ymin;
	float width = 0.0, height = 0.0;

	if(CHECK_NULL(text) || CHECK_NULL(glyphset)) {
		return -1;
	}

	compute_glyphset_string_bbox(text, glyphset, escape_mode, &width, &height);

	switch(halign) {
		default:
		case GLHTUI_LEFT:
			xmin = 0.0;
			break;
		case GLHTUI_CENTER:
			xmin = -width * 0.5;
			break;
		case GLHTUI_RIGHT:
			xmin = -width;
			break;
	}

	switch(valign) {
		default:
		case GLHTUI_BOTTOM:
			ymin = -height;
			break;
		case GLHTUI_MIDDLE:
			ymin = -height * 0.5;
			break;
		case GLHTUI_TOP:
			ymin = 0.0;
			break;
	}

	glPushMatrix();
	glTranslatef(x + xmin, y + ymin, z);
	glEnable(GL_TEXTURE_2D);

	htColor(r, g, b, a);

	float pen_x = 0;
	float tabstop = glyphset->glyphs['0'].width * DEFAULT_TABSTOP;
	size_t length = strlen(text);
	struct nl_term_state ts = NL_TERM_STATE_INITIALIZER;
	for(size_t i = 0; i < length; i++) {
		unsigned int c = ((unsigned char *)text)[i];

		if (c == 0x1b && escape_mode <= FILTER_COLORS) {
			// Parse an ANSI color escape sequence
			// TODO: Consider adding a custom sequence hook into nlutils to e.g. have 38;[X];nnn control alpha
			int ret = nl_term_parse_ansi_color(text + i, &ts);
			if (ret > 0) {
				// TODO: Support underline, bold, reverse, strikethrough, italics, etc. even with the default color

				float lr = r;
				float lg = g;
				float lb = b;
				float la = a;

				if (escape_mode == USE_COLORS) {
					if (ts.fg.color_type != NL_TERM_COLOR_DEFAULT) {
						lr = ts.fg.r / 255.0;
						lg = ts.fg.g / 255.0;
						lb = ts.fg.b / 255.0;
					}

					switch (ts.intensity) {
						case NL_TERM_FAINT:
							la = 0.65 * MIN_NUM(1.0, a);
							break;

						case NL_TERM_BOLD:
							la = a;
							break;

						default:
							la = 0.85 * MIN_NUM(1.0, a);
							break;
					}
				}

				htColor(lr, lg, lb, la);

				i += ret - 1;
				continue;
			} else {
				ERROR_OUT("Escape parsing returned %d for \\e%s\n", ret, text + i + 1);
			}
		}

		glCallList(glyphset->glyphs[c].dl);

		switch (c) {
			case '\t':
				float prior_x = pen_x;
				pen_x = tabstop * (floorf(pen_x / tabstop) + 1);
				glTranslatef(pen_x - prior_x, 0.0, 0.0);
				break;

			case '\r':
				// TODO: support centering each line individually?
				glTranslatef(-pen_x, -glyphset->heightmax * 1.05, 0.0);
				pen_x = 0;
				break;

			case '\b':
				if (pen_x > 0 && i > 0) {
					unsigned int c2 = ((unsigned char *)text)[i - 1];
					pen_x -= glyphset->glyphs[c2].width;
					glTranslatef(-glyphset->glyphs[c2].width, 0.0, 0.0);
				}
				break;

			default:
				pen_x += glyphset->glyphs[c].width;
				glTranslatef(glyphset->glyphs[c].width, 0.0, 0.0);
				break;
		}
	}

	glPopMatrix();

	return 0;
}
