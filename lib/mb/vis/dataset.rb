# frozen_string_literal: true

module MB
  module Vis
    # A group of points and labels in the window, which are drawn and moved
    # together.  Get one from MB::Vis.dataset.
    #
    # This only has the ID of a dataset.  Changes are sent to the window, which
    # shows them in its next frame, so any thread can use these methods.
    #
    # Example:
    #     wave = MB::Vis.dataset(1)
    #     wave.update(points: points, draw: :lines, thickness: 2, color: :hue_fade)
    #     wave.move(z: 1)
    class Dataset
      # The ID of the dataset.  Datasets with negative IDs are overlays, which
      # don't move with the camera.
      attr_reader :id

      def initialize(id)
        @id = Integer(id)
      end

      # Makes any number of changes, in order, without drawing between them.
      # These are the same as in FastGL.state (and #state):
      #
      # :points - An NArray to replace all points; see FastGL.push.  Keeps
      #           labels and everything else.
      # :parent - The ID of a dataset (or a Dataset) to move along with, or nil.
      #           Ignored, with a message, if it already belongs to this one.
      # :visible - From 0 (or false) to 1 (or true).
      # :position, :scale, :rotation, :pre_rotation - Arrays of x, y, and z.
      #           Rotations are in degrees; :pre_rotation is done before scaling.
      # :draw - :points, :lines, :triangles, :triangle_fan, :quads, or :default.
      # :thickness - The width of lines in pixels, rounded down.  Points are 2
      #              pixels larger.
      # :stipple - True for dashed lines.
      # :color - :normal, :hue, :fade, :hue_fade, or :alpha (normal blending,
      #          instead of adding colors together).
      # :depth - Which points can cover others: :always, :lequal, etc. as in
      #          glDepthFunc.
      # :clear_depth - True to draw over everything drawn before the dataset.
      # :idle_speed - The speed of the animation for datasets without any points.
      # :subset - An array of the first index and number of points to draw (nil
      #           for the rest), or nil to draw all points.
      # :offset - A Hash with a :distance (x, y, and z) to add to the position of
      #           points after every :interval points (default 1), or nil.
      # :vectors - A Hash for drawing lines from points to an :axis (:x, :y, or
      #            :z), with an optional :interval (default 1), :offset for the
      #            first point, and :thickness; or nil.
      # :clip - A Hash with an array of the minimum and maximum to draw for any of
      #         :x, :y, and :z (either can be nil), and true for :labels to also
      #         clip labels; or nil.
      #
      # These do something to the dataset:
      #
      # :append, :prepend - An NArray to add to the end or start.
      # :append_shift, :prepend_shift - The same, but also removes as many points
      #           from the other end, for scrolling.
      # :remove_first, :remove_last - A number of points to remove.
      # :move, :turn - x, y, and z to add to the position or rotation.
      # :resize - x, y, and z to multiply the scale by.
      # :jump - True to skip the animation for earlier changes, or one or more of
      #         :visible, :position, :scale, :rotation, and :pre_rotation.
      # :home - True to remove the position, scale, and rotations.
      # :clear - True to remove points, labels, and the subset and vectors, and
      #          reset :stipple, :color, :depth, and :clear_depth.  To keep
      #          those, replace :points with an array without any rows.
      # :reset - True to go back to the animation for datasets without points.
      # :destroy - True to remove the dataset.  Later changes will create it again.
      #
      # :timeout - See FastGL.push.
      #
      # Returns true, or false if the window was too busy and :timeout was given.
      #
      # To change several datasets in the same frame, use MB::Vis.update.
      def update(timeout: nil, **changes)
        FastGL.update_datasets({ id => changes }, timeout: timeout)
      end

      # Replaces all points.  See #update.
      def points=(points)
        update(points: points)
      end

      # Adds points to the end.  Use +shift: true+ to remove as many from the
      # start.
      def append(points, shift: false, timeout: nil)
        update((shift ? :append_shift : :append) => points, timeout: timeout)
      end

      # Adds points to the start.  Use +shift: true+ to remove as many from the
      # end.
      def prepend(points, shift: false, timeout: nil)
        update((shift ? :prepend_shift : :prepend) => points, timeout: timeout)
      end

      # Moves from the current position.
      def move(x: 0, y: 0, z: 0)
        update(move: [x, y, z])
      end

      # Turns from the current rotation, in degrees.
      def turn(x: 0, y: 0, z: 0)
        update(turn: [x, y, z])
      end

      # Multiplies the current scale.
      def resize(x: 1, y: 1, z: 1)
        update(resize: [x, y, z])
      end

      # Fades in.
      def show
        update(visible: true)
      end

      # Fades out.
      def hide
        update(visible: false)
      end

      # Removes points and labels, and resets some settings.  See :clear in
      # #update.
      def clear
        update(clear: true)
      end

      # Removes the dataset.
      def destroy
        update(destroy: true)
      end

      # Returns what the dataset contains once the window has made all earlier
      # changes, or nil if it doesn't exist.  See FastGL.state.
      def state(timeout: 5)
        FastGL.state(timeout: timeout)[:datasets][id]
      end
    end
  end
end
