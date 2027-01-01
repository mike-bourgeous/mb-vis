FROM docker.io/library/ruby:4.1.0

ARG DEBIAN_FRONTEND=noninteractive
# Second line: headers for the extension (keep in sync with CI's main.yml).
# Third line: running and debugging GL; xvfb and Mesa's software renderer
# allow opening a window without a display (xvfb-run -a COMMAND).
# Fourth line: testing tools.  openbox, xdotool, and wmctrl are for testing windows
# (KEYBOARD_SPECS in the README), ffmpeg is for recordings, and shellcheck is for
# dock.sh.  ImageMagick, for screenshots and comparing pictures, is already in the
# base image.
# Fifth line: headers for building the gems of other projects that use mb-vis,
# like mb-sound, to test them together.
RUN apt-get -y update && apt-get -y upgrade && apt-get -y --no-install-recommends install \
	build-essential bash-completion git pkgconf vim less ripgrep jq \
	libgl-dev libglu-dev libglx-dev xorg-dev libfreetype-dev libpng-dev fonts-dejavu-core \
	xvfb xauth x11-utils mesa-utils libgl1-mesa-dri libegl1 gdb valgrind \
	openbox xdotool wmctrl ffmpeg shellcheck \
	libsamplerate0-dev libasound2-dev libjack-jackd2-dev

# GPU: with Docker's NVIDIA runtime these choose the driver libraries to mount
# (graphics for GL and EGL, display for X11, utility for nvidia-smi).  Podman
# takes its list from the CDI spec instead.  See dock.sh.
ENV NVIDIA_VISIBLE_DEVICES=all
ENV NVIDIA_DRIVER_CAPABILITIES=graphics,display,utility

COPY .bash_aliases /root/.bash_aliases
COPY .bashrc /root/.bashrc

# Compile outside of /mb-vis, which is shared with the host, so the host and the
# container don't overwrite each other's files (see Rakefile)
ENV MB_VIS_BUILD_DIR=/build
ENV RUBYLIB=/build/lib

# (.dockerignore keeps tmp/, compiled files, and private folders out)
# The repo has the same path as in other projects' containers, so that paths in
# shared notes mean the same thing everywhere.  It used to be /app.
RUN mkdir /mb-vis && ln -s /mb-vis /app
COPY . /mb-vis
RUN cd /mb-vis && bundle install && bundle exec rake clean compile

VOLUME /mb-vis
WORKDIR /

# Mountain Time is the project's clock for dated folders, notes, and listings
# (maintainer, 2026-11-17); the link and /etc/timezone are for tools that do
# not read TZ.
ENV TZ=America/Denver
RUN ln -sfn /usr/share/zoneinfo/$TZ /etc/localtime && echo $TZ > /etc/timezone

# Claude
ENV IS_DEMO=1
# Per-machine config at /claude, with shared folders mounted inside it by
# dock.sh (see the comment at the top of dock.sh).
ENV CLAUDE_CONFIG_DIR=/claude
RUN mkdir -p /claude && curl -fsSL https://claude.ai/install.sh | bash

# GitHub: per-machine config at /gh, mounted by dock.sh from LOCAL_GH (see
# the comment at the top of dock.sh)
ENV GH_CONFIG_DIR=/gh
RUN mkdir -p /gh && \
	wget https://github.com/cli/cli/releases/download/v2.102.0/gh_2.102.0_linux_amd64.deb && \
	dpkg -i gh_2.102.0_linux_amd64.deb && \
	rm gh_2.102.0_linux_amd64.deb

# Git identity for commits made in the container (dock.sh passes the host's
# `git config user.name`/`user.email`; empty means none, as before).  Last so
# a change of identity doesn't rebuild the layers above.
ARG GIT_USER_NAME=
ARG GIT_USER_EMAIL=
RUN if [ -n "$GIT_USER_NAME" ]; then git config --system user.name "$GIT_USER_NAME"; fi && \
	if [ -n "$GIT_USER_EMAIL" ]; then git config --system user.email "$GIT_USER_EMAIL"; fi

WORKDIR /mb-vis
CMD /bin/bash
