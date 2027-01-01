/* freetype.h - text drawing with FreeType, from glhtui */
#ifndef _GLHTUI_FREETYPE_H_
#define _GLHTUI_FREETYPE_H_

#include <GL/gl.h>

/* Text justification */
typedef enum {
	GLHTUI_LEFT,
	GLHTUI_CENTER,
	GLHTUI_RIGHT
} glhtui_halign;

/* Vertical alignment */
typedef enum {
	GLHTUI_BOTTOM,
	GLHTUI_MIDDLE,
	GLHTUI_TOP
} glhtui_valign;


/* Single glyph rendered to a texture */
typedef struct {
	GLuint texture;			/* The OpenGL texture */
	float width;			/* The width in OpenGL screen space (screen space is -aspect to aspect) */
	float height;			/* The height in OpenGL screen space (screen space is 1.0 to -1.0) */
	GLuint dl;			/* The OpenGL display list used to draw this glyph */
} glhtui_glyph;

/* Glyph set */
typedef struct {
	int pxheight;			/* The font size of this glyph set */
	float heightmax;		/* The maximum height of a character in OpenGL screen space (1.0 to -1.0) */
	glhtui_glyph glyphs[256];	/* The array of rendered characters (0 is never rendered) */
} glhtui_glyphset;

typedef enum glhtui_escape_mode {
	// Allow ANSI escape sequences to change text color
	USE_COLORS,

	// Parse but ignore ANSI escape sequences
	FILTER_COLORS,

	// Display ANSI escape sequences as-is
	IGNORE_COLORS,
} glhtui_escape_mode;


glhtui_glyphset *render_glyphset(const char *fontfilename, int pxheight);
void delete_glyphset(glhtui_glyphset *glyphset);
int compute_glyphset_string_bbox(char *text, glhtui_glyphset *glyphset, glhtui_escape_mode escape_mode, float *width, float *height);
int draw_glyphset_string(char *text, glhtui_glyphset *glyphset, glhtui_halign halign, glhtui_valign valign, glhtui_escape_mode escape_mode, float x, float y, float z, float r, float g, float b, float a);

#endif /* _GLHTUI_FREETYPE_H_ */

