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
      def open(title = 'mb-vis', width: 1000, height: 1000, fullscreen: false)
        FastGL.create_window(title, width, height, fullscreen)
        FastGL.init_gl(true, true)
      end

      # Opens a window and displays visualizations until the user closes it.
      # Visualization commands are read from a named pipe (see vis.c for some of
      # the commands), which should be written to by another process.
      #
      # Yields the path to the pipe, if a block is given.  Parameters are the
      # same as for #open.
      def run(...)
        self.open(...)
        path = FastGL.vis_init
        yield path if block_given?

        while poll
          FastGL.vis_draw
          swap
        end
      ensure
        FastGL.vis_cleanup
        close if FastGL.open?
      end

      # Closes the OpenGL window.
      def close
        FastGL.kill_window
      end

      # Handles window events, such as resizing and key presses.  Call this once
      # per frame.  Alt+Enter toggles fullscreen.
      #
      # Returns false if the user asked to close the window (e.g. with its close
      # button or Escape), true otherwise.  The window stays open until #close.
      def poll
        FastGL.handle_events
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
