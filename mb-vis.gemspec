# frozen_string_literal: true

require_relative 'lib/mb/vis/version'

Gem::Specification.new do |spec|
  spec.name = 'mb-vis'
  spec.version = MB::Vis::VERSION
  spec.authors = ['Mike Bourgeous']
  spec.email = ['mike@mikebourgeous.com']

  spec.summary = 'Ruby wrapper around my C/OpenGL visualization framework'
  spec.homepage = 'https://github.com/mike-bourgeous/mb-vis'
  spec.required_ruby_version = '>= 4.0.10'

  spec.metadata['homepage_uri'] = spec.homepage
  spec.metadata['allowed_push_host'] = 'https://rubygems.org'
  spec.metadata['source_code_uri'] = 'https://github.com/mike-bourgeous/mb-vis'
  spec.metadata['rubygems_mfa_required'] = 'true'

  # Specify which files should be added to the gem when it is released.
  # The `git ls-files -z` loads the files in the RubyGem that have been added into git.
  gemspec = File.basename(__FILE__)
  spec.files = IO.popen(%w[git ls-files -z], chdir: __dir__, err: IO::NULL) do |ls|
    ls.readlines("\x0", chomp: true).reject do |f|
      (f == gemspec) ||
        f.start_with?(*%w[bin/ Gemfile spec/ Dockerfile dock.sh .])
    end
  end
  spec.bindir = 'exe'
  spec.executables = spec.files.grep(%r{\Aexe/}) { |f| File.basename(f) }
  spec.require_paths = ['lib']
  spec.extensions = ['ext/mb/vis/fast_gl/extconf.rb']

  # Uncomment to register a new dependency of your gem
  # spec.add_dependency "example-gem", ">= 1.0"

  spec.add_dependency 'mb-util', '>= 0.1.29.usegit'
  spec.add_dependency 'numo-narray-alt', '>= 0.10.5', '< 0.13'

  # Rake
  spec.add_development_dependency 'rake', '>= 13.0'
  spec.add_development_dependency 'rake-compiler'

  # Testing and linting
  spec.add_development_dependency 'rspec'
  spec.add_development_dependency 'rubocop'
  spec.add_development_dependency 'rubocop-rake'
  spec.add_development_dependency 'rubocop-rspec'

  # Console
  spec.add_development_dependency 'pry'
  spec.add_development_dependency 'pry-byebug'
  spec.add_development_dependency 'pry-doc'
end
