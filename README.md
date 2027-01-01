# MB::Vis

A direct Ruby wrapper around my C visualization code from a personal project
called "glhtui."  This lets Ruby code display data in an OpenGL window, which
runs in its own thread.

The initial version only works fully with NVidia's proprietary drivers on Linux
systems using X11, due to how different GL implementations handle line
thickness.

## Installation

Add the Git sources to the application's Gemfile:

```ruby
gem 'mb-util', github: 'mike-bourgeous/mb-util'
gem 'mb-vis', github: 'mike-bourgeous/mb-vis'
```

## Usage

```ruby
require 'mb/vis'

MB::Vis::GL.start(width: 1280, height: 720)

# Columns are x, y, z, red, green, blue, alpha, and disconnect
points = Numo::SFloat[
  [-0.5, 0.5, 0, 1, 0, 0, 1, 1],
  [0, -0.5, 0, 0, 1, 0, 1, 0],
  [0.5, 0.5, 0, 0, 0, 1, 1, 0]
]

dataset = MB::Vis.dataset(1)
dataset.update(points: points, draw: :lines, thickness: 5)
dataset.turn(y: 45)

sleep 5
MB::Vis::GL.stop
```

See `lib/mb/vis/dataset.rb` for everything that can be changed.  To change
several datasets in the same frame, which is also faster, use `update`:

```ruby
MB::Vis.update(1 => { position: [0, 1, 0] }, 2 => { visible: 0.5 })
```

Labels, grids, axes, and the camera don't have methods yet.  Use commands for
those, which are sent in order with other changes:

```ruby
MB::Vis::FastGL.push('CAMERA 0 0 3 20 30 0')
```

To see what the window is displaying, including everything that was pushed so
far, use `state`:

```ruby
state = MB::Vis::FastGL.state
state[:camera][:rotation]     # => [0.0, 0.0, 0.0]
state[:datasets].keys         # => [-100, 0, 1]
state[:datasets][1][:points]  # => Numo::SFloat#shape=[3,8] ...
```

See `ext/mb/vis/fast_gl/vis.c` for some of the commands.  To display commands
from a file:

```bash
bin/vis spec/vis_testcases/polar_grid.txt
```

Only errors and warnings are printed.  To see more about what the window is
doing, set the `MB_VIS_VERBOSE` environment variable to 1, or use
`MB::Vis::FastGL.verbose = true`.

## Development

After checking out the repo, run `bin/setup` to install dependencies. Then, run
`rake spec` to run the tests. You can also run `bin/console` for an interactive
prompt that will allow you to experiment.

### Testing

Running the specs with `bundle exec rspec` opens and closes some small windows
on your screen.  To keep them off of your screen, or to run the specs on a
system without a display, use Xvfb:

```bash
xvfb-run -a -s '-noreset -screen 0 1280x1024x24' bundle exec rspec
```

Without `-noreset`, Xvfb restarts every time a window closes, and the next
window occasionally fails to open.

Without a display, the specs that need a window are skipped.

The specs for keyboard shortcuts are also skipped, unless `KEYBOARD_SPECS` is set
to 1.  They need `xdotool` and a window manager, and press keys in whichever
window has focus, so run them in Xvfb:

```bash
xvfb-run -a -s '-noreset -screen 0 1280x1024x24' bash -c 'openbox & KEYBOARD_SPECS=1 bundle exec rspec'
```

### Releasing

To install this gem onto your local machine, run `bundle exec rake install`. To
release a new version, update the version number in `version.rb`, and then run
`bundle exec rake release`, which will create a git tag for the version, push
git commits and the created tag, and push the `.gem` file to
[rubygems.org](https://rubygems.org).

## Contributing

Bug reports and pull requests are welcome on GitHub at
https://github.com/mike-bourgeous/mb-vis.
