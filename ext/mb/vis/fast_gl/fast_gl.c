/*
 * MB::Vis::FastGL: OpenGL window creation code.
 *
 * Copied from a personal project called glhtui, which in turn was loosely
 * based on the glx OpenGL initialization code from the Neon-Helium game
 * development tutorials.
 */

#include <ruby.h>

// TODO: copy the code

void Init_fast_gl(void)
{
	VALUE mb = rb_define_module("MB");
	VALUE vis = rb_define_module_under(mb, "Vis");
	VALUE fast_gl = rb_define_module_under(vis, "FastGL");

	RB_GC_GUARD(fast_gl); // TODO: remove when fast_gl is used
}
