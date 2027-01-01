/* freetype.h - font-related functions and definitions */
#ifndef _GLHTUI_FREETYPE_H_
#define _GLHTUI_FREETYPE_H_

/* Freetype headers */
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GLYPH_H


/*** Definitions ***/


/*** Types ***/
/* Text justification */
typedef enum {
	GLHTUI_LEFT,
	GLHTUI_CENTER,
	GLHTUI_RIGHT
} glhtui_justify, glhtui_halign;

/* Vertical alignment */
typedef enum {
	GLHTUI_BOTTOM,
	GLHTUI_MIDDLE,
	GLHTUI_TOP
} glhtui_valign;


/* Single glyph rendered to a texture */
typedef struct {
	unsigned char character;	/* The character contained in the glyph - '\0' if this glyph is not rendered */
	GLuint texture;			/* The OpenGL texture */
	int px_w;			/* The width in pixels of the character within the texture (screen space is 0 to xres) */
	int px_h;			/* The height in pixels of the character within the texture (screen space is 0 to yres) */
	float u;			/* The width of the texture in OpenGL texture space (px_w / surface->width) */
	float v;			/* The height of the texture in OpenGL texture space (px_h / surface->height) */
	float width;			/* The width in OpenGL screen space (screen space is -aspect to aspect) */
	float height;			/* The height in OpenGL screen space (screen space is 1.0 to -1.0) */
	GLuint dl;			/* The OpenGL display list used to draw this glyph */
} glhtui_glyph;

/* Glyph set */
typedef struct {
	char *fontname;			/* The name of the font rendered in this glyph set */
	int pxheight;			/* The font size of this glyph set */
	int px_wmax;			/* The maximum width of a character in pixels (0 to xres) */
	int px_hmax;			/* The maximum height of a character in pixels (o to yres) */
	float widthmax;			/* The maximum width of a character in OpenGL screen space (-aspect to aspect) */
	float heightmax;		/* The maximum height of a character in OpenGL screen space (1.0 to -1.0) */
	glhtui_glyph glyphs[256];	/* The array of rendered characters (some of which may be uninitialized) */
} glhtui_glyphset;

typedef enum glhtui_escape_mode {
	// Allow ANSI escape sequences to change text color
	USE_COLORS,

	// Parse but ignore ANSI escape sequences
	FILTER_COLORS,

	// Display ANSI escape sequences as-is
	IGNORE_COLORS,
} glhtui_escape_mode;


/*** Functions/variables from freetype.c ***/
int glhtui_freetype_init();
void glhtui_freetype_cleanup();
int render_string_texture(char *text, char *fontfilename, int pxheight, 
			  int *width, int *height, glhtui_justify justify,
			  unsigned char r, unsigned char g, unsigned char b,
			  GLuint *texture);
glhtui_surface *render_string_surface(char *text, char *fontfilename, int pxheight, 
				      int *width, int *height, glhtui_justify justify,
				      unsigned char r, unsigned char g, unsigned char b);


int render_glyph(unsigned char character, char *fontfilename, int pxheight, glhtui_glyph *glyph);
void unload_glyph(glhtui_glyph *glyph);
glhtui_glyphset *render_glyphset(char *fontfilename, int pxheight);
void delete_glyphset(glhtui_glyphset *glyphset);
int compute_glyphset_string_bbox(char *text, glhtui_glyphset *glyphset, glhtui_escape_mode escape_mode, float *width, float *height);
int draw_glyphset_string(char *text, glhtui_glyphset *glyphset, glhtui_halign halign, glhtui_valign valign, glhtui_escape_mode escape_mode, float x, float y, float z, float r, float g, float b, float a);
int draw_glyphset_string_box(char *text, glhtui_glyphset *glyphset, glhtui_halign halign, glhtui_valign valign, float x, float y, float z, float minwidth, float maxwidth, float r, float g, float b, float a);


extern glhtui_glyphset *glhtui_glyphset_serif, *glhtui_glyphset_sans, *glhtui_glyphset_bigsans, *glhtui_glyphset_mono;


#endif /* _GLHTUI_FREETYPE_H_ */

