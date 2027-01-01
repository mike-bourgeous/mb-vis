/*
 * Text drawing for visualization labels (see vis_font.h).
 */
#include <stdlib.h>

#include "vis_font.h"

glhtui_glyphset *render_glyphset(__attribute__((unused)) const char *filename, int pxheight)
{
	glhtui_glyphset *font = calloc(1, sizeof(*font));

	if (font) {
		font->pxheight = pxheight;
	}

	return font;
}

void delete_glyphset(glhtui_glyphset *font)
{
	free(font);
}

void draw_glyphset_string(__attribute__((unused)) const char *text, __attribute__((unused)) glhtui_glyphset *font,
		__attribute__((unused)) glhtui_halign halign, __attribute__((unused)) glhtui_valign valign,
		__attribute__((unused)) glhtui_color_mode color_mode,
		__attribute__((unused)) float x, __attribute__((unused)) float y, __attribute__((unused)) float z,
		__attribute__((unused)) float r, __attribute__((unused)) float g, __attribute__((unused)) float b, __attribute__((unused)) float a)
{
}
