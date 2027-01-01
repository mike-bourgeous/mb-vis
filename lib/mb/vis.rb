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

    # Changes any number of datasets in the same frame.  This is also faster than
    # changing them separately.  Each key is a Dataset or the ID of one, and each
    # value is a Hash of changes for Dataset#update.
    #
    # Example:
    #     MB::Vis.update(wave => { points: points }, 2 => { position: [0, 1, 0] })
    #
    #     changes = bars.to_h { |bar| [bar, { visible: 0.5 }] }
    #     MB::Vis.update(**changes)
    #
    # See Dataset#update for +:timeout+ and the return value.
    def self.update(timeout: nil, **changes)
      FastGL.update_datasets(changes, timeout: timeout)
    end
  end
end
