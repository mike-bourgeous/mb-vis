# frozen_string_literal: true

require 'mkmf'

have_func('rb_thread_lock_native_thread', 'ruby/thread.h') # Ruby 3.3+

have_library('X11')
have_library('Xext')
have_library('Xrandr')
have_library('GL')
have_library('GLU')

pkg_config('freetype2') or abort 'FreeType is required (install libfreetype-dev)'
pkg_config('libpng') or abort 'libpng is required (install libpng-dev)'

with_cflags("#{$CFLAGS} -O3 -ggdb3 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-address-of-packed-member " \
            "#{ENV['EXTRACFLAGS']} -std=gnu17 -D_XOPEN_SOURCE -D_ISOC99_SOURCE -D_GNU_SOURCE") do
  create_makefile('mb/vis/fast_gl')
end
