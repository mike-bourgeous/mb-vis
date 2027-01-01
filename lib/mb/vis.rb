# frozen_string_literal: true

require 'zlib'

require 'numo/narray' # the extension uses its C functions

require_relative 'vis/version'

# Extensions (not require_relative: RubyGems may install them outside of lib/)
require 'mb/vis/fast_gl'

require_relative 'vis/gl'
require_relative 'vis/dataset'

module MB
  # Displays points, lines, and labels in an OpenGL window.  See GL.start and
  # Dataset.
  module Vis
    class Error < StandardError; end

    # Returns a Dataset for changing the dataset with the given ID, which is
    # created by the first change if it doesn't exist.
    def self.dataset(id)
      Dataset.new(id)
    end
  end
end
