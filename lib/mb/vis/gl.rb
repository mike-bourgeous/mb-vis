# frozen_string_literal: true

module MB
  module Vis
    # Methods for interacting with the OpenGL window.
    module GL
      module_function

      # Creates a window and initializes OpenGL in that window.  There is only
      # one global window per application process.
      #
      # title - The window title (also used as window class for window managers).
      # :width - Window width (excluding frame).
      # :height - Window height (excluding frame).
      # :fullscreen - Whether to make the window fullscreen.
      def open(title = 'mb-vis', width: 1000, height: 1000, fullscreen: false, refresh: 120, refresh_range: 180)
        FastGL.create_window(title, width, height, false, fullscreen, refresh, refresh_range)
        FastGL.init_gl(true, true)
      end

      # Closes the OpenGL window.
      def close
        FastGL.kill_window
      end

      # Swaps the front and back buffers.
      #
      # Returns the number of screen refreshes since the last swap.
      def swap
        FastGL.swap_buffers_sync
      end
    end
  end
end
