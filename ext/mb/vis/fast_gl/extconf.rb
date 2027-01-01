# frozen_string_literal: true

require 'mkmf'

with_cflags("#{$CFLAGS} -O3 -ggdb3 -Wall -Wextra -Werror -Wno-unused-parameter #{ENV['EXTRACFLAGS']} -std=gnu17 " \
            '-D_XOPEN_SOURCE -D_ISOC99_SOURCE -D_GNU_SOURCE') do
  create_makefile('mb/vis/fast_gl')
end
