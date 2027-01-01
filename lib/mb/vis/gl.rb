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
      # the commands), which should be written to by another process or thread.
      # Other Ruby threads can run while this waits.
      #
      # Yields the path to the pipe, if a block is given.  Parameters are the
      # same as for #open.
      def run(...)
        self.open(...)
        opened = true
        path = FastGL.vis_init
        yield path if block_given?

        FastGL.vis_loop
      ensure
        if opened
          FastGL.vis_cleanup
          close
        end
      end

      # Like #run, but displays visualizations in a separate thread, and returns
      # the path to the pipe once the window is ready.  The window belongs to
      # that thread, so other methods that use the window will raise an error
      # elsewhere.  The block, if given, is called in the window's thread.
      def start(*, **)
        raise 'Visualization was already started' if running?

        ready = Queue.new
        @thread = run_in_thread(ready, *, **) { |path| yield path if block_given? }

        ready.pop || begin
          # Raises the error that stopped the thread, if there was one
          stop
          raise 'The window closed before it was ready'
        end
      end

      # Returns a new Thread for #start, which adds the pipe's path to +ready+
      # when the window opens, or closes +ready+ if it can't be opened.
      def run_in_thread(ready, *, **)
        Thread.new do
          # If the window can't be opened, #start raises the error instead
          Thread.current.report_on_exception = false

          run(*, **) do |path|
            yield path
            Thread.current.report_on_exception = true
            ready << path
          end
        ensure
          ready.close
        end
      end
      private_class_method :run_in_thread

      # Closes the window opened by #start, and waits for its thread to finish.
      # Does nothing if the user already closed the window.
      #
      # :drain - How many seconds to wait first for the window to handle
      #          everything from FastGL.push (e.g. the end of a recording).
      def stop(drain: 0)
        deadline = now + drain
        sleep 0.005 while running? && FastGL.pending.positive? && now < deadline

        @thread&.kill&.join
      ensure
        @thread = nil
      end

      def now
        Process.clock_gettime(Process::CLOCK_MONOTONIC)
      end
      private_class_method :now

      # Returns true if the window opened by #start is still open.
      def running?
        !!@thread&.alive?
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
