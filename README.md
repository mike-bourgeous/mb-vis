# MB::Vis

A direct Ruby wrapper around my C visualization code from a personal project
called "glhtui."  This provides a cross-process way for Ruby code to display
data in an OpenGL window.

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

TODO: Write usage instructions here

## Development

After checking out the repo, run `bin/setup` to install dependencies. Then, run
`rake spec` to run the tests. You can also run `bin/console` for an interactive
prompt that will allow you to experiment.

To install this gem onto your local machine, run `bundle exec rake install`. To
release a new version, update the version number in `version.rb`, and then run
`bundle exec rake release`, which will create a git tag for the version, push
git commits and the created tag, and push the `.gem` file to
[rubygems.org](https://rubygems.org).

## Contributing

Bug reports and pull requests are welcome on GitHub at
https://github.com/mike-bourgeous/mb-vis.
