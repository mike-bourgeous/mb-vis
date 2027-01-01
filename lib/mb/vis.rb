# frozen_string_literal: true

require 'zlib'

require 'numo/narray' # the extension uses its C functions

require_relative 'vis/version'

# Extensions (not require_relative: RubyGems may install them outside of lib/)
require 'mb/vis/fast_gl'

require_relative 'vis/gl'

module MB
  module Vis
    class Error < StandardError; end
    # Your code goes here...
  end
end
