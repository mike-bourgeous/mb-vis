/*
 * Text drawing for visualization labels.
 *
 * TODO: port glhtui's freetype.c; labels aren't drawn yet.
 */
#ifndef MB_VIS_FONT_H_
#define MB_VIS_FONT_H_

typedef enum { GLHTUI_LEFT, GLHTUI_CENTER, GLHTUI_RIGHT } glhtui_halign;
typedef enum { GLHTUI_TOP, GLHTUI_MIDDLE, GLHTUI_BOTTOM } glhtui_valign;
typedef enum { USE_COLORS, FILTER_COLORS } glhtui_color_mode;

typedef struct {
	int pxheight;
} glhtui_glyphset;

glhtui_glyphset *render_glyphset(const char *filename, int pxheight);
void delete_glyphset(glhtui_glyphset *font);
void draw_glyphset_string(const char *text, glhtui_glyphset *font, glhtui_halign halign, glhtui_valign valign,
		glhtui_color_mode color_mode, float x, float y, float z, float r, float g, float b, float a);

#endif /* MB_VIS_FONT_H_ */
