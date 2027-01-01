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
end
