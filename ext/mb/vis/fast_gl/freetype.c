/* freetype.c - functions for creating textures from strings and fonts */
/* Note: this code probably sucks, because it's my first time with freetype */
#include "glhtui.h"

/* Global glyphsets for use by functions that don't need their own fonts */
glhtui_glyphset *glhtui_glyphset_serif, *glhtui_glyphset_sans, *glhtui_glyphset_bigsans, *glhtui_glyphset_mono;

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

/* Renders global glyphsets */
int glhtui_freetype_init() /* {{{ */
{
	/* Render the glyphsets */
	// TODO: Replace Vera with Deja Vu
	glhtui_glyphset_serif = render_glyphset("/usr/share/fonts/glhtui/VeraSe.ttf", 20);
	glhtui_glyphset_sans = render_glyphset("/usr/share/fonts/glhtui/VeraBd.ttf", 20);
	glhtui_glyphset_bigsans = render_glyphset("/usr/share/fonts/glhtui/VeraBd.ttf", 64);
	glhtui_glyphset_mono = render_glyphset("/usr/share/fonts/glhtui/VeraMono.ttf", 20);

	/* Test for failed glyphset creation */
	if(glhtui_glyphset_serif == NULL || glhtui_glyphset_sans == NULL || glhtui_glyphset_bigsans == NULL || glhtui_glyphset_mono == NULL) {
		return -1;
	}

	return 0;
} /* }}} */

/* Cleans up global glyphsets */
void glhtui_freetype_cleanup() /* {{{ */
{
	delete_glyphset(glhtui_glyphset_serif);
	delete_glyphset(glhtui_glyphset_sans);
	delete_glyphset(glhtui_glyphset_mono);
	glhtui_glyphset_serif = NULL;
	glhtui_glyphset_sans = NULL;
	glhtui_glyphset_mono = NULL;
} /* }}} */

/* This function based on function from freetype2 tutorial part 2 */
int compute_string_bbox(char *text, int n_glyphs, FT_Glyph *glyphs, FT_Vector *pos, FT_BBox *stbbox)
{
	FT_BBox bbox;
	int i;

	if(!text || !stbbox || !glyphs || !pos) {
		bbox.xMin = bbox.yMin = 0;
		bbox.xMax = bbox.yMax = 0;
		return -1;
	}

	bbox.xMin = bbox.yMin = 32767;
	bbox.xMax = bbox.yMax = -32768;
	
	for(i = 0; i < n_glyphs; i++) {
		FT_BBox glyph_bbox;

		FT_Glyph_Get_CBox(glyphs[i], ft_glyph_bbox_pixels, &glyph_bbox);
		glyph_bbox.xMin += pos[i].x;
		glyph_bbox.xMax += pos[i].x;
		glyph_bbox.yMin += pos[i].y;
		glyph_bbox.yMax += pos[i].y;

		if(glyph_bbox.xMin < bbox.xMin) {
			bbox.xMin = glyph_bbox.xMin;
		}
		
		if(glyph_bbox.xMax > bbox.xMax) {
			bbox.xMax = glyph_bbox.xMax;
		}

		if(glyph_bbox.yMin < bbox.yMin) {
			bbox.yMin = glyph_bbox.yMin;
		}

		if(glyph_bbox.yMax > bbox.yMax) {
			bbox.yMax = glyph_bbox.yMax;
		}
	}

	if(bbox.xMin > bbox.xMax) {
		bbox.xMin = 0;
		bbox.xMax = 0;
		bbox.yMin = 0;
		bbox.yMax = 0;
	}

	/* printf("glhtui-freetype: yMin: %i, yMax: %i\n", bbox.yMin, bbox.yMax); */
		
	*stbbox = bbox;

	return 0;
}


/*
 * This is a pretty slow routine; it has lots of conditionals that execute for
 * each pixel.  It could be optimized by making separate routines for each
 * possible source and target pixel type, and moving all the conditionals out
 * of the loops.
 */
static void draw_ft_bitmap(glhtui_surface *render_surface, FT_Bitmap *ftbitmap, int xdest, int ydest, unsigned char r, unsigned char g, unsigned char b)
{
	int xsrc, ysrc, x, y;
	unsigned char *readptr = NULL;
	unsigned char *writeptr = NULL;
	int pxsize;

	if(!render_surface || !ftbitmap || !render_surface->data) {
		return;
	}

	if(render_surface->alpha) {
		pxsize = 4;
	} else {
		pxsize = 3;
	}

	/* Support for other pixel modes can be added later */
	switch((FT_Pixel_Mode)ftbitmap->pixel_mode) {
		case FT_PIXEL_MODE_GRAY:
			if(ftbitmap->num_grays != 256) {
				printf("Only 8-bit grays supported\n");
				break;
			}
			readptr = ftbitmap->buffer;

			/* Draw the bitmap */
			for(ysrc = 0; ysrc < (int)ftbitmap->rows; ysrc++, readptr += ftbitmap->pitch) {
				y = ydest + ysrc;
				/* Don't draw rows that fall outside the target bitmap */
				if(y < 0 || y >= (int)render_surface->height) {
					continue;
				}

				/* Draw the row */
				writeptr = render_surface->data + pxsize * (y * render_surface->width + xdest);
				for(xsrc = 0; xsrc < (int)ftbitmap->width; xsrc++, writeptr += pxsize) {
					x = xdest + xsrc;
					/* Don't draw pixels that fall outside the target bitmap */
					if(x < 0 || x >= (int)render_surface->width) {
						continue;
					}
					
					/* printf("drawing, srcx: %i destx: %i pxsize: %i val: %i writeptr: %x\n", xsrc, x, pxsize, readptr[xsrc], writeptr); */
					if(render_surface->alpha) {
						//if(readptr[xsrc]) {
							writeptr[0] = r & 0xFF;
							writeptr[1] = g & 0xFF;
							writeptr[2] = b & 0xFF;
							writeptr[3] = readptr[xsrc];
						//}
					} else {
						if(readptr[xsrc]) {
							/* This could be changed to handle other num_grays values */
							writeptr[0] = (((r & 0xFF) * readptr[x]) + (writeptr[0] * (255 - readptr[x]))) >> 8;
							writeptr[1] = (((g & 0xFF) * readptr[x]) + (writeptr[1] * (255 - readptr[x]))) >> 8;
							writeptr[2] = (((b & 0xFF) * readptr[x]) + (writeptr[2] * (255 - readptr[x]))) >> 8;
						}
					}
				}
			}
			break;

		default:
			ERROR_OUT("Unsupported freetype pixel mode 0x%x\n", ftbitmap->pixel_mode);
			break;
	}
}

/* Zero on success, -1 on failure.  Delete the texture with unload_texture. */
int render_string_texture(char *text, char *fontfilename, int pxheight, 
			  int *width, int *height, glhtui_justify justify,
			  unsigned char r, unsigned char g, unsigned char b,
			  GLuint *texture)
{
	glhtui_surface *text_surface;
	/*
	int w = pow(2.0, ceil(log(width) / log(2)));
	int h = pow(2.0, ceil(log(height) / log(2)));
	*/
	*width = pow(2.0, ceil(log(*width - 1) / log(2)));
	*height = pow(2.0, ceil(log(*height - 1) / log(2)));


	if(!text || !fontfilename || !texture) {
		return -1;
	}
	
	if(!(text_surface = render_string_surface(text, fontfilename, pxheight, width, height, justify, r, g, b))) {
		fprintf(stderr, "glhtui: render_string_texture: unable to render text surface: %s\n", text);
		return -1;
	}

	opengl_texture(text_surface, texture);

	destroy_surface(text_surface);
	
	return 0;
}

/* Surface pointer on success, NULL on failure.  Delete with destroy_surface(). */
glhtui_surface *render_string_surface(char *text, char *fontfilename, int pxheight, 
				      int *width, int *height, glhtui_justify justify,
				      unsigned char r, unsigned char g, unsigned char b)
{
	glhtui_surface	*text_surface;
	FT_Library	ftlibrary;
	FT_Face		ftface;
	int		error;
	int		w, h;
	int		w2, h2;
	int		dummy_w, dummy_h;
	int		start_x, start_y;
	int		descender; // TODO: use ascender
	
	FT_UInt		glyph_index;
	FT_Bool		use_kerning;
	FT_UInt		previous = 0;
	int		pen_x = 0, pen_y = 0;
	FT_Glyph	*glyphs;
	FT_Vector	*pos;
	FT_UInt		num_glyphs = 0;

	struct stat ttfstat;

	/* For any NULL argument, return with error */
	if(CHECK_NULL(fontfilename) || CHECK_NULL(fontfilename[0]) || CHECK_NULL(text)) {
		return NULL;
	}

	/* width and height may be NULL - if so, point them at a dummy variable */
	if(!width) {
		dummy_w = 0;
		width = &dummy_w;
	}
	if(!height) {
		dummy_h = 0;
		height = &dummy_h;
	}

	/* See if the file exists - if not, try the current directory */
	if(stat(fontfilename, &ttfstat)) {
		fontfilename = rindex(fontfilename, '/') + 1;
		if(stat(fontfilename, &ttfstat)) {
			fprintf(stderr, "Unable to stat file %s: %s\n", fontfilename, strerror(errno));
			return NULL;
		}
	}
	
	if(ttfstat.st_size == 0) {
		fprintf(stderr, "File %s is empty\n", fontfilename);
		return NULL;
	}


	error = FT_Init_FreeType(&ftlibrary);
	if(error) {
		fprintf(stderr, "Couldn't init freetype\n");
		return NULL;
	}

	/* Load the font */
	error = FT_New_Face(ftlibrary, fontfilename, 0, &ftface);
	if(error == FT_Err_Unknown_File_Format) {
		fprintf(stderr, "Couldn't load font %s: invalid or unsupported format\n", fontfilename);
		FT_Done_FreeType(ftlibrary);
		return NULL;
	} else if(error) {
		fprintf(stderr, "Couldn't load font %s\n", fontfilename);
		FT_Done_FreeType(ftlibrary);
		return NULL;
	}

	/* Select Unicode character set */
	error = FT_Select_Charmap(ftface, FT_ENCODING_UNICODE);
	if (error) {
		fprintf(stderr, "Couldn't select character encoding for font %s: %d\n", fontfilename, error);
		return NULL;
	}

	/* If the specified font height is negative, ignore any font height in the string */
	if(pxheight < 0) {
		pxheight = -pxheight;
	} else {
		/* Check for a font size specification in the string */
		if(text[0] == '^' && strlen(text) > 1) {
			int new_pxheight;
			char *new_text = text;

			errno = 0;
			new_pxheight = strtoul(&text[1], &new_text, 10);

			/* Check for an error in the conversion */
			if(errno) {
				perror("glhtui: freetype.c: No font height found after '^' character");
			} else {
				pxheight = new_pxheight;
				text = new_text;
			}
		}
	}

	/* Check for a font color specification in the string */
	if(text[0] == '|' && strlen(text) > 6) {
		unsigned long color;
		char *new_text;

		/* Prevent reading more than 6 characters (RGB) */
		if((new_text = strndup(&text[1], 6)) == NULL) {
			perror("glhtui: freetype.c: Couldn't duplicate color text");
		} else {
			errno = 0;
			color = strtoul(new_text, NULL, 16);

			if(errno) {
				perror("glhtui: freetype.c: No color found after '|' character");
			} else {
				r = (color & 0xff0000) >> 16;
				g = (color & 0xff00) >> 8;
				b = (color & 0xff);
				text = &text[7]; /* Skip "|RRGGBB" */

				DEBUG_OUT("glhtui: freetype.c: parsed 0x%06lx: red: %i green: %i blue: %i\n", color, r, g, b);
			}
			
			free(new_text);
		}
	}
	
	/* Set the desired font size */
	error = FT_Set_Pixel_Sizes(ftface, 0, pxheight);
	if(error) {
		fprintf(stderr, "Couldn't set font size to %i\n", pxheight);
	}

	// TODO: use ascender
	// ascender = FT_MulFix(ftface->ascender, ftface->size->metrics.x_scale) / 64;
	descender = FT_MulFix(ftface->descender, ftface->size->metrics.x_scale) / 64;
	
	/* Load the glyphs in the string */
	glyphs = calloc(strlen(text), sizeof(FT_Glyph));
	pos = calloc(strlen(text), sizeof(FT_Vector));

	use_kerning = FT_HAS_KERNING(ftface);

	for(int i = 0; text[i] != '\0'; i++) {
		unsigned char c8 = ((unsigned char *)text)[i];
		uint32_t c32 = c8;

		if (c32 < ARRAY_SIZE(replacements) && replacements[c8] > 0) {
			DEBUG_OUT("Replace %c/%02x with %04x\n", c8, (unsigned int)c8, replacements[c8]);
			c32 = replacements[c8];
		} else {
			DEBUG_OUT("Do not replace %c/%02x\n", c8, (unsigned int)c8);
			c32 = c8;
		}

		glyph_index = FT_Get_Char_Index(ftface, c32);
	
		if(use_kerning && previous && glyph_index) {
			FT_Vector kerndelta;

			FT_Get_Kerning(ftface, previous, glyph_index, FT_KERNING_DEFAULT, &kerndelta);

			pen_x += kerndelta.x/* >> 6*/;
		}

		pos[num_glyphs].x = pen_x;
		pos[num_glyphs].y = pen_y;

		// TODO: Support color emoji with FT_LOAD_COLOR
		// See https://gist.github.com/jokertarot/7583938#gistcomment-3327566
		error = FT_Load_Glyph(ftface, glyph_index, FT_LOAD_DEFAULT);
		if(error) {
			continue;
		}

		error = FT_Get_Glyph(ftface->glyph, &glyphs[num_glyphs]);
		if(error) {
			continue;
		}

		pen_x += ftface->glyph->advance.x/* >> 6*/;

		// TODO: Handle tabstops in rendered string surfaces (see glyphset rendering for existing tabstop support)

		previous = glyph_index;
		num_glyphs++;
	}

	/* Calculate the pixel size of the text */
	/* See older versions for alternate calculation methods */
	w = pen_x / pow(2.0, 6);
	h = pxheight + abs(descender); // TODO: use ascender
	
	//printf("glhtui-freetype: text_w: %i text_h: %i width: %i height: %i\n", w, h, *width, *height);
	if(*width < w) {
		/* Round dimensions up to the nearest power of two to make room for the text */
		w2 = pow(2.0, ceil(log(w - 1) / log(2)));
	} else {
		w2 = *width;
	}
	if(*height < h) {
		h2 = pow(2.0, ceil(log(h - 1) / log(2)));
	} else {
		h2 = *height;
	}
	//printf("glhtui-freetype: w2: %i h2: %i\n", w2, h2);

	// Use a 1-pixel surface for zero-width/height characters
	if (w2 < 1) {
		w2 = 1;
	}
	if (h2 < 1) {
		h2 = 1;
	}

	*width = w2;
	*height = h2;
	
	/* Allocate image */
	if(!(text_surface = create_surface(*width, *height, 1))) {
		fprintf(stderr, "glhtui: render_string_surface: unable to allocate memory for text surface or invalid surface dimensions: %s\n", text);
		for(unsigned int i = 0; i < num_glyphs; i++) {
			FT_Done_Glyph(glyphs[i]);
		}
		error = FT_Done_Face(ftface);
		if(error) {
			fprintf(stderr, "Couldn't close font %s\n", fontfilename);
		}
		error = FT_Done_FreeType(ftlibrary);
		if(error) {
			fprintf(stderr, "Couldn't close freetype\n");
		}
		if(glyphs) {
			free(glyphs);
		}
		if(pos) {
			free(pos);
		}

		return NULL;
	}

	/* Fill in surface values with text information */
	text_surface->px_w = w;
	text_surface->px_h = h;
	text_surface->gl_u = (float)w / (float)w2;
	text_surface->gl_v = (float)h / (float)h2;
	text_surface->gl_w = ((float)w / (float)xres) * 2.0; // FIXME: consistent pixel sizes regardless of window size
	text_surface->gl_h = ((float)h / (float)yres) * 2.0;

	/* Shift start position according to desired text alignment */
	switch(justify) {
		default:
		case GLHTUI_LEFT:
			start_x = 0;
			break;
		case GLHTUI_CENTER:
			start_x = (*width - w) / 2;
			break;
		case GLHTUI_RIGHT:
			start_x = (*width - w);
			break;
	}
	start_y = 0;

	for(unsigned int i = 0; i < num_glyphs; i++) {
		FT_Glyph image;
		FT_Vector pen = {0, 0};

		image = glyphs[i];
		
		pen_x = start_x + (pos[i].x >> 6);
		pen_y = start_y + (pos[i].y >> 6);

		error = FT_Glyph_To_Bitmap(&image, FT_RENDER_MODE_NORMAL, &pen, 0);

		if(!error) {
			FT_BitmapGlyph bit = (FT_BitmapGlyph)image;

			draw_ft_bitmap(text_surface, &bit->bitmap, pen_x + bit->left, pxheight - bit->top /*pen_y - h + bit->top*/, r, g, b);
			FT_Done_Glyph(image);
		}

		FT_Done_Glyph(glyphs[i]);
	}

	error = FT_Done_Face(ftface);
	if(error) {
		fprintf(stderr, "Couldn't close font %s\n", fontfilename);
	}
	error = FT_Done_FreeType(ftlibrary);
	if(error) {
		fprintf(stderr, "Couldn't close freetype\n");
	}
	if(glyphs) {
		free(glyphs);
	}
	if(pos) {
		free(pos);
	}

	return text_surface;
}


/* this could be more efficient by keeping the font open while rendering the entire glyph set */
int render_glyph(unsigned char character, char *fontfilename, int pxheight, glhtui_glyph *glyph)
{
	int w = 0, h = 0;
	char text[2];
	glhtui_surface *text_surface;

	if(CHECK_NULL(fontfilename) || CHECK_NULL(glyph)) {
		return -1;
	}

	text[0] = character;
	text[1] = '\0';

	/*
	if(render_string_texture(text, fontfilename, pxheight, &w, &h, GLHTUI_LEFT, 255, 255, 255, &(glyph->texture))) {
		return -1;
	}
	*/

	/*
	printf("glhtui: render_glyph: new size: %ix%i\n", w, h);
	*/
	if(!(text_surface = render_string_surface(text, fontfilename, pxheight, &w, &h, GLHTUI_LEFT, 255, 255, 255))) {
		perror("glhtui: render_glyph: unable to render text surface");
		return -1;
	}

	/* Create the OpenGL texture */
	opengl_texture(text_surface, &(glyph->texture));
	
	/* Copy data from the surface to the glyph */
	glyph->character = character;
	glyph->px_w = text_surface->px_w;
	glyph->px_h = text_surface->px_h;
	glyph->u = text_surface->gl_u;
	glyph->v = text_surface->gl_v;
	glyph->width = text_surface->gl_w * (float)xres / (float)yres; // FIXME: consistent pixel size regardless of window resizing
	glyph->height = text_surface->gl_h;

	if(glyph->u > 1.0 || glyph->v > 1.0) {
		DEBUG_OUT("GARFIELD!!!  u(%f) or v(%f) is greater than one for character %c!\n", glyph->u, glyph->v, character);
	}

	/* The surface is no longer needed, so discard it */
	destroy_surface(text_surface);

	/* Create an OpenGL display list for the glyph */
	glyph->dl = glGenLists(1);

	glNewList(glyph->dl, GL_COMPILE);
	{
		float xmin = 0;
		float ymin = 0;
		float xmax = glyph->width;
		float ymax = glyph->height;
		float u = glyph->u;
		float v = glyph->v;
		
		/* Draw the glyph's quad */
		glBindTexture(GL_TEXTURE_2D, glyph->texture);
		glBegin(GL_QUADS);
		{
			glTexCoord2f(0.0, v);
			glVertex2f(xmin, ymin);
			glTexCoord2f(0.0, 0.0);
			glVertex2f(xmin, ymax);
			glTexCoord2f(u, 0.0);
			glVertex2f(xmax, ymax);
			glTexCoord2f(u, v);
			glVertex2f(xmax, ymin);
		}
		glEnd();
	}
	glEndList();

	/* For some reason _'s don't render right in some circumstances */
	if(character == '_') {
		DEBUG_OUT("glhtui: render_glyph: rendered underscore: w: %f, h: %f, px_w: %i, px_h: %i, u: %f, v: %f\n",
				glyph->width, glyph->height,
				glyph->px_w, glyph->px_h,
				glyph->u, glyph->v);
	}

	/* FIXME: this is quite wrong */
	/*
	GLHTUI_FIXME("calculation FIXME of width and height is wrong");
	ratio = (float)pxheight / (float)h;
	glyph->px_w = ratio * w;
	glyph->px_h = ratio * h;
	glyph->u = ratio * ((float)glyph->px_w / (float)glyph->px_h);
	glyph->v = ratio;
	glyph->width = ((float)glyph->px_w / (float)xres) * 2.0;
	glyph->height = ((float)glyph->px_h / (float)yres) * 2.0;
	*/

	return 0;
}

/* This does not free the memory used by *glyph */
void unload_glyph(glhtui_glyph *glyph) /* {{{ */
{
	if(CHECK_NULL(glyph) || glyph->character == '\0') {
		return;
	}

	glDeleteLists(glyph->dl, 1);

	unload_texture(&(glyph->texture));
} /* }}} */

glhtui_glyphset *render_glyphset(char *fontfilename, int pxheight) /* {{{ */
{
	glhtui_glyphset *glyphset;
	int i;

	if(CHECK_NULL(fontfilename)) {
		return NULL;
	}

	INFO_OUT("Rendering font %s at %dpx\n", fontfilename, pxheight);

	if((glyphset = calloc(1, sizeof(glhtui_glyphset))) == NULL) {
		perror("glhtui: render_glyphset: couldn't allocate glyphset");
		return NULL;
	}

	glyphset->pxheight = pxheight;
	glyphset->px_wmax = glyphset->px_hmax = -1;
	glyphset->widthmax = glyphset->heightmax = -1.0;

	/* Render the entire ASCII+Latin-1 character set */
	for(i = 1; i <= 255; i++) {
		render_glyph(i, fontfilename, pxheight, &(glyphset->glyphs[i]));
		if(glyphset->glyphs[i].px_w > glyphset->px_wmax) {
			glyphset->px_wmax = glyphset->glyphs[i].px_w;
		}
		if(glyphset->glyphs[i].px_h > glyphset->px_hmax) {
			glyphset->px_hmax = glyphset->glyphs[i].px_h;
		}
		if(glyphset->glyphs[i].width > glyphset->widthmax) {
			glyphset->widthmax = glyphset->glyphs[i].width;
		}
		if(glyphset->glyphs[i].height > glyphset->heightmax) {
			glyphset->heightmax = glyphset->glyphs[i].height;
		}
	}

	// Make the minus the same width as the plus (also see character
	// replacement in render_string_surface).  TODO: support Unicode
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

	if((glyphset->fontname = strdup(fontfilename)) == NULL) {
		perror("glhtui: render_glyphset: unable to duplicate font name");
	}

	return glyphset;
} /* }}} */

void delete_glyphset(glhtui_glyphset *glyphset)
{
	int i;
	if(!CHECK_NULL(glyphset)) {
		if(glyphset->fontname) {
			free(glyphset->fontname);
		}
		for(i = 0; i < 255; i++) {
			unload_glyph(&(glyphset->glyphs[i]));
		}
		free(glyphset);
	}
}

// TODO: Allow specifying the tabstop either as a parameter or using an escape sequence
const float DEFAULT_TABSTOP = 4.5;

/* int compute_glyphset_string_bbox(unsigned char *text, glhtui_glyphset *glyphset, float *width, float *height) - calculates OpenGL screen space bounding box {{{ */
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
				ERROR_OUT("Escape parsing returned %d for \\e%s\n", ret, text + i + 1); // XXX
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
/* }}} */	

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
	//glEnable(GL_BLEND);
			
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
				ERROR_OUT("Escape parsing returned %d for \\e%s\n", ret, text + i + 1); // XXX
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

/* Draws a string using the specified glyphset with an outline that is at least minwidth/(TODO: height/multiline) and at most maxwidth */
int draw_glyphset_string_box(char *text, glhtui_glyphset *glyphset, glhtui_halign halign, glhtui_valign valign, float x, float y, float z, float minwidth, float maxwidth, float r, float g, float b, float a)
{
	float xmin, ymin;
	float w, h;

	if(CHECK_NULL(text) || CHECK_NULL(glyphset)) {
		return -1;
	}

	w = 0.0;
	h = glyphset->heightmax * 1.52;

	if(strlen(text)) {
		compute_glyphset_string_bbox(text, glyphset, USE_COLORS, &w, NULL);
	}

	/* Always leave enough room for one more character in the box */
	w += glyphset->widthmax;

	if(w < minwidth) {
		w = minwidth;
	}

	if(w > maxwidth) {
		w = maxwidth;
	}

	switch(halign) {
		default:
		case GLHTUI_LEFT:
			xmin = w * 0.5 - glyphset->widthmax * 0.5;
			break;
		case GLHTUI_CENTER:
			xmin = 0.0;
			break;
		case GLHTUI_RIGHT:
			xmin = -w * 0.5 + glyphset->widthmax * 0.5;
			break;
	}

	switch(valign) {
		default:
		case GLHTUI_BOTTOM:
			ymin = -glyphset->heightmax * 0.5;
			break;
		case GLHTUI_MIDDLE:
			ymin = 0.0;
			break;
		case GLHTUI_TOP:
			ymin = glyphset->heightmax * 0.5;
			break;
	}

	glPushMatrix();
	glTranslatef(x, y, z);
	glDisable(GL_TEXTURE_2D);

	glBegin(GL_LINE_LOOP);
	{
		htColor(r, g, b, a);
		glVertex2f(-w * 0.5 + xmin, h * 0.5 + ymin);
		glVertex2f(w * 0.5 + xmin, h * 0.5 + ymin);
		glVertex2f(w * 0.5 + xmin, -h * 0.5 + ymin);
		glVertex2f(-w * 0.5 + xmin, -h * 0.5 + ymin);
		glVertex2f(-w * 0.5 + xmin, h * 0.5 + ymin);
	}
	glEnd();

	glPopMatrix();

	return draw_glyphset_string(text, glyphset, halign, valign, USE_COLORS, x, y, z, r, g, b, a);
}


