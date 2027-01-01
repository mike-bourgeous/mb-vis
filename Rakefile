# frozen_string_literal: true

require 'bundler/setup'
require 'bundler/gem_tasks'

require 'mb-util'
MB::U.sigquit_backtrace

require 'rspec/core/rake_task'
RSpec::Core::RakeTask.new(:spec)

require 'rubocop/rake_task'
RuboCop::RakeTask.new

task default: %i[spec rubocop]

require 'rake/extensiontask'
Rake::ExtensionTask.new 'mb-vis-fast_gl' do |ext|
  ext.name = 'fast_gl'
  ext.ext_dir = 'ext/mb/vis/fast_gl'
  ext.lib_dir = 'lib/mb/vis'

  # The container sets this so it doesn't share compiled files with the host.
  # RUBYLIB must include its lib/ directory (see Dockerfile).
  if (build_dir = ENV['MB_VIS_BUILD_DIR'])
    ext.tmp_dir = File.join(build_dir, 'tmp')
    ext.lib_dir = File.join(build_dir, 'lib/mb/vis')
  end
end
