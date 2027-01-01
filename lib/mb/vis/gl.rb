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
        opened = true
        FastGL.init_gl(true, true)
        ready = true
        nil
      ensure
        close if opened && !ready
      end

      # Opens a window and displays visualizations until the user closes it.
      # Other Ruby threads can run while this waits, and can send commands and
      # data with FastGL.push.
      #
      # Yields once the window is ready, if a block is given.  Parameters are
      # the same as for #open.
      def run(...)
        self.open(...)
        opened = true
        FastGL.vis_init
        yield if block_given?

        FastGL.vis_loop
      ensure
        if opened
          FastGL.vis_cleanup
          close
        end
      end

      # Like #run, but displays visualizations in a separate thread, and returns
      # once the window is ready.  The window belongs to that thread, so other
      # methods that use the window will raise an error elsewhere.  The block,
      # if given, is called in the window's thread.
      def start(*, **)
        raise 'Visualization was already started' if running?

        ready = Queue.new
        @thread = run_in_thread(ready, *, **) { yield if block_given? }

        ready.pop || begin
          # Raises the error that stopped the thread, if there was one
          stop
          raise 'The window closed before it was ready'
        end
        nil
      end

      # Returns a new Thread for #start, which adds true to +ready+ when
      # the window opens, or closes +ready+ if it can't be opened.
      def run_in_thread(ready, *, **)
        Thread.new do
          # If the window can't be opened, #start raises the error instead
          Thread.current.report_on_exception = false

          run(*, **) do
            yield
            Thread.current.report_on_exception = true
            ready << true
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
        self.drain(drain)
        thread = @thread
        thread&.kill&.join
      ensure
        # Another thread might have opened a new window by now
        @thread = nil if @thread.equal?(thread)
      end

      # Waits up to +timeout+ seconds for the window to handle everything from
      # FastGL.push.
      def drain(timeout)
        deadline = now + timeout
        sleep 0.005 while running? && FastGL.pending.positive? && now < deadline
      end

      # Waits for the user to close the window opened by #start, e.g. at the end
      # of a script.
      def wait
        thread = @thread
        thread&.join
      ensure
        @thread = nil if @thread.equal?(thread) && !running?
      end

      def now
        Process.clock_gettime(Process::CLOCK_MONOTONIC)
      end
      private_class_method :now

      # Sends saved commands to the window, e.g. from Plot::Glhtui#debug_frames.
      # These are the same as for FastGL.push, except that BINDATA lines are
      # followed by points, as 7 floats and an integer for each.
      #
      # input - An IO or similar object, or the name of a file, which may be
      #         compressed with gzip if it ends with .gz.
      def replay(input)
        if input.is_a?(String)
          reader = input.end_with?('.gz') ? Zlib::GzipReader : File
          return reader.open(input) { |f| replay(f) }
        end

        while (line = input.gets)
          count = line.b[/\ABINDATA (\d+)/n, 1]
          FastGL.push(count ? read_points(input, count.to_i) : line)
        end
      end

      # Returns an NArray with up to +count+ points read from +input+.
      def read_points(input, count)
        data = input.read(count * 32).to_s
        shape = [data.bytesize / 32, 8]
        return Numo::SFloat.zeros(shape) if shape[0].zero?

        data = data.byteslice(0, shape[0] * 32)
        points = Numo::SFloat.from_binary(data, shape)
        points[true, 7] = Numo::Int32.from_binary(data, shape)[true, 7]
        points
      end
      private_class_method :read_points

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
