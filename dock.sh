#!/bin/bash
# MB - Claude code container environment
# Used with Podman (or Docker) on Ubuntu Linux, with NVIDIA GPU access
#
# Usage: ./dock.sh [options] [-- docker run arguments...]
#   --build              rebuild the image (and remove the old container)
#   --recreate           remove the container and create it again (options
#                        below only apply when the container is created)
#   --ro HOST:CONTAINER  mount a host folder read-only (repeatable), e.g.
#                        --ro ~/devel/glhtui:/glhtui
#   --mount HOST:CONTAINER
#                        mount a host folder read-write (repeatable)
#                        (folders to always mount go in ~/.mb-vis-mounts; see
#                        LOCAL_MOUNTS below)
#   --x11                let the container open windows on this X display.  Any
#                        X client can read the keyboard and control other
#                        windows, so this is off unless asked for.
#   --no-gpu             run without the NVIDIA GPU, with software GL only
#                        (env MB_VIS_GPU=0)
#   -h, --help           this help
# Arguments after `--` go to `docker run` as they are (only when creating).
# Containers run in Mountain Time (TZ=America/Denver); switch an existing one
# without recreating it: ln -sfn /usr/share/zoneinfo/America/Denver /etc/localtime && echo America/Denver > /etc/timezone
# CPU weight: a new container is created with --cpu-shares $CPU_SHARES (default
# 256, a quarter of the normal 1024; CPU_SHARES=0 leaves it out): the weight
# of the container's cgroup when CPUs are contended; it limits nothing while
# CPUs are idle.  An existing container takes it without being recreated:
#   podman update --cpu-shares 256 mb-vis
# A cgroup's weight only counts against its SIBLINGS.  A rootless Podman
# container usually sits in the user manager's user.slice, beside other
# containers, while desktop programs sit in app.slice and session.slice, so
# the container's own weight ranks it among containers only; the slice's weight
# is what ranks containers against the desktop.  See where things are with `systemd-cgls`
# or `cat /proc/PID/cgroup`, and lower every rootless container at once with
#   systemctl --user set-property user.slice CPUWeight=20
# (kept across logins; `systemctl --user revert user.slice` undoes it).  This
# script never changes the slice: that reaches beyond this container.

APPNAME=mb-vis

set -eu

# Claude Code's config is split in two so two machines can share one repo
# (e.g. the Mac's checkout, sshfs-mounted on Linux):
# - LOCAL_CLAUDE (per machine, never shared): credentials, .claude.json,
#   sessions, daemon sockets and PIDs, history, transcripts, caches.  Mounted
#   at /claude, which is CLAUDE_CONFIG_DIR in the container.
# - SHARED_CLAUDE (in the repo, gitignored): memory, skills, plans, rules,
#   commands, agents, output-styles, and workflows, bind-mounted over those
#   folders inside /claude.  Directories only (single files like
#   settings.json, keybindings.json, and the user CLAUDE.md stay per machine;
#   put shared personal instructions in rules/ instead).  plugins/ stays per
#   machine too: it holds install caches and paths.
REPO_DIR="$(cd "$(dirname "$0")" && pwd)"
LOCAL_CLAUDE="${LOCAL_CLAUDE:-$HOME/.mb-vis-claude}"
SHARED_CLAUDE="${SHARED_CLAUDE:-$REPO_DIR/.claude-shared}"
SHARED_DIRS="memory:projects/-mb-vis/memory skills:skills plans:plans rules:rules commands:commands agents:agents output-styles:output-styles workflows:workflows"
# GitHub CLI config (gh's login token and settings), per machine and never
# shared, like LOCAL_CLAUDE: mounted at /gh, which is GH_CONFIG_DIR in the
# container.
LOCAL_GH="${LOCAL_GH:-$HOME/.mb-vis-gh}"
# Folders to mount every time, per machine and never shared.  Each line has a
# host folder, its path in the container, and ro or rw.  Paths with spaces need
# quotes.  --ro and --mount replace a line with the same path in the container.
#   ~/devel/mb-util   /mb-util   ro
#   "~/My Videos"     /videos    ro   # comment
LOCAL_MOUNTS="${LOCAL_MOUNTS:-$HOME/.mb-vis-mounts}"
# X11 login cookie for --x11, rewritten each time this script runs because it
# changes with every desktop login.  Mounted at /x11.
LOCAL_X11="${LOCAL_X11:-$HOME/.mb-vis-x11}"

usage()
{
	sed -n '4,21p' "$0" | sed 's/^# \{0,1\}//'
}

build=0
recreate=0
x11=0
gpu="${MB_VIS_GPU:-1}"
no_gpu=0  # --no-gpu given
extra_mounts=()
run_args=()
while [[ $# -gt 0 ]]; do
	case "$1" in
		--build) build=1 ;;
		--recreate) recreate=1 ;;
		--x11) x11=1 ;;
		--no-gpu) gpu=0; no_gpu=1 ;;
		--ro|--mount)
			if [[ $# -lt 2 || "$2" != *:* ]]; then
				echo "$1 needs HOST:CONTAINER"
				exit 1
			fi
			[[ "$1" = --ro ]] && extra_mounts+=("$2:ro") || extra_mounts+=("$2")
			shift ;;
		--ro=*) extra_mounts+=("${1#--ro=}:ro") ;;
		--mount=*) extra_mounts+=("${1#--mount=}") ;;
		--) shift; run_args=("$@"); break ;;
		-h|--help) usage; exit 0 ;;
		*) echo "Unknown option: $1"; echo; usage; exit 1 ;;
	esac
	shift
done

trap echo EXIT

hl()
{
	msg="$*"
	printf "\n\033[1;33m%s\n" "$msg"
	printf "=%.0s" `seq 1 ${#msg}`
	printf "\033[0m\n\n"
}

# True if the container is running, or with -a, if it exists at all.
exists()
{
	docker ps "$@" --format '{{.Names}}' 2>/dev/null | grep -qx "$APPNAME"
}

# True when docker is Podman, which takes the GPU from a CDI spec.
podman()
{
	docker --version 2>&1 | grep -qi podman
}

# Prints the host files and device nodes that the NVIDIA CDI spec names but
# that don't exist now.  The spec is fixed when it is written; a driver upgrade
# renames libraries, and /dev/dri/cardN can change with the other cards or boot
# options.  A spec in /var/run/cdi hides one in /etc/cdi.  (From mb-landscape.)
cdi_missing()
{
	local dir path
	for dir in ${MB_VIS_CDI_DIRS:-/var/run/cdi /etc/cdi}; do
		[[ -r "$dir/nvidia.yaml" ]] || continue
		sed -nE 's/^[[:space:]]*(- )?(path|hostPath):[[:space:]]*"?(\/[^"]*[^"[:space:]])"?[[:space:]]*$/\3/p' "$dir/nvidia.yaml" |
			sort -u |
			while IFS= read -r path; do
				if [[ ! -e "$path" ]]; then
					echo "$path"
				fi
			done
		return
	done
}

CDI_GENERATE="sudo nvidia-ctk cdi generate --output=/etc/cdi/nvidia.yaml"

# Says what a stale CDI spec names that is gone, and how to renew it.
# Returns false, having said nothing, if the spec is sound.
cdi_stale()
{
	local missing
	missing="$(cdi_missing)"
	[[ -n "$missing" ]] || return 1
	echo "The NVIDIA CDI spec is out of date.  It names what this machine doesn't have now:"
	echo "$missing" | head -5 | sed 's/^/  /'
	echo "Write it again (and remove any older /var/run/cdi/nvidia.yaml, which hides it):"
	echo "  $CDI_GENERATE"
}

# Copy this display's cookie to $LOCAL_X11, with its address family set to
# "any" (ffff) because the container's hostname differs from the host's.
write_x11_cookie()
{
	mkdir -p "$LOCAL_X11"
	chmod 700 "$LOCAL_X11"
	(umask 077; : > "$LOCAL_X11/Xauthority")
	xauth nlist "$DISPLAY" | sed 's/^..../ffff/' | xauth -f "$LOCAL_X11/Xauthority" nmerge -
}

if [[ $x11 = 1 ]]; then
	if [[ -z "${DISPLAY:-}" || ! -d /tmp/.X11-unix ]] || ! command -v xauth > /dev/null; then
		echo "--x11 needs a local X display (DISPLAY and /tmp/.X11-unix) and the xauth command."
		exit 1
	fi
fi

# Prints a string without the quotes around it, if there are any.
unquote()
{
	if [[ "$1" = [\"\']* ]]; then
		printf '%s' "${1:1:${#1}-2}"
	else
		printf '%s' "$1"
	fi
}

# Prints HOST:CONTAINER:MODE for each line of $LOCAL_MOUNTS that isn't replaced
# by a command line option.
listed_mounts()
{
	local line host ctr mode spec number=0
	local path="(\"[^\"]*\"|'[^']*'|[^[:space:]\"']+)"
	local format="^${path}[[:space:]]+${path}[[:space:]]+(ro|rw)([[:space:]]+#.*)?\$"
	[[ -f "$LOCAL_MOUNTS" ]] || return 0
	while read -r line || [[ -n "$line" ]]; do
		number=$((number + 1))
		host='' ctr='' mode=''
		[[ -z "$line" || "$line" = \#* ]] && continue
		if [[ "$line" =~ $format ]]; then
			host="$(unquote "${BASH_REMATCH[1]}")"
			ctr="$(unquote "${BASH_REMATCH[2]}")"
			mode="${BASH_REMATCH[3]}"
		fi
		# Colons separate the parts of a mount, so they can't be in a path
		if [[ "$host" != [/~]* || "$ctr" != /* || "$host$ctr" = *:* ]]; then
			echo "$LOCAL_MOUNTS line $number should be: HOST_FOLDER CONTAINER_PATH ro|rw" >&2
			echo "(with quotes around paths that have spaces, and no colons)" >&2
			return 1
		fi
		for spec in ${extra_mounts[@]+"${extra_mounts[@]}"}; do
			spec="${spec#*:}"
			[[ "${spec%%:*}" = "$ctr" ]] && continue 2
		done
		echo "${host/#\~/$HOME}:$ctr:$mode"
	done < "$LOCAL_MOUNTS"
}

# Checks the folders to mount before anything is built or removed.  A missing
# one would be created empty, and a disk that isn't mounted looks empty.
if [[ $build = 1 || $recreate = 1 ]] || ! exists -a; then
	all_mounts=(${extra_mounts[@]+"${extra_mounts[@]}"})
	listed="$(listed_mounts)" || exit 1
	while IFS= read -r spec; do
		[[ -n "$spec" ]] && all_mounts+=("$spec")
	done <<< "$listed"

	for spec in ${all_mounts[@]+"${all_mounts[@]}"}; do
		src="${spec%%:*}"
		if [[ ! -d "$src" ]]; then
			echo "$src is not a directory (is the disk mounted?).  Nothing was changed."
			exit 1
		fi
		if [[ -z "$(ls -A "$src")" ]]; then
			if [[ "$spec" = *:ro ]]; then
				echo "$src is empty (is the disk mounted?).  Nothing was changed."
				exit 1
			fi
			echo "Note: $src is empty."
		fi
	done
fi

# Claude Code names a project's folder after its path, which was /app.  Checked
# before the old container is removed, because that one still works.
if { [[ $build = 1 || $recreate = 1 ]] || ! exists -a; } && compgen -G "$LOCAL_CLAUDE/projects/-app/*.jsonl" > /dev/null; then
	echo "$LOCAL_CLAUDE/projects/-app has conversations from when the repo was at /app."
	echo "With the container stopped, rename that folder to -mb-vis first, or Claude Code"
	echo "won't find them.  Nothing was changed."
	exit 1
fi

# Check the CDI spec before anything is built or removed, so a stale one
# doesn't cost the old container.
if [[ "$gpu" = 1 ]] && { [[ $build = 1 || $recreate = 1 ]] || ! exists -a; } && podman; then
	if ! nvidia-ctk cdi list 2>/dev/null | grep -q 'nvidia.com/gpu=all'; then
		echo "No NVIDIA CDI spec found.  Generate one (or use --no-gpu):"
		echo "  $CDI_GENERATE"
		exit 1
	fi
	if cdi_stale; then
		echo "(or use --no-gpu; nothing was changed)"
		exit 1
	fi
fi

if [[ $build = 1 ]]; then
	hl "Building"
	# (from the repo, not the current directory: run from elsewhere, `.` built
	# the wrong context; mb-landscape's note, 2026-11-04)
	docker build "$REPO_DIR" -f "$REPO_DIR/Dockerfile" -t $APPNAME \
		--build-arg GIT_USER_NAME="$(git -C "$REPO_DIR" config user.name || true)" \
		--build-arg GIT_USER_EMAIL="$(git -C "$REPO_DIR" config user.email || true)"
	recreate=1
fi

if [[ $recreate = 1 ]] && exists -a; then
	hl "Removing old container"
	docker rm -f $APPNAME
fi

if exists -a && [[ ${#extra_mounts[@]} -gt 0 || ${#run_args[@]} -gt 0 || $x11 = 1 || $no_gpu = 1 ]]; then
	echo "The container exists, so --ro/--mount/--x11/--no-gpu/-- arguments don't apply; add --recreate."
	exit 1
fi

# (the folder exists only if a container was ever created with --x11)
if [[ $x11 = 1 || -d "$LOCAL_X11" ]] && [[ -n "${DISPLAY:-}" ]] && command -v xauth > /dev/null; then
	write_x11_cookie
fi

if exists; then
	hl "Attaching"
	docker exec -it $APPNAME /bin/bash

elif exists -a; then
	hl "Resuming"
	# Podman reads the spec again at each start, so renewing it is enough.
	if podman && cdi_stale; then
		echo "(a container made with the GPU can't start until then)"
	fi
	docker restart $APPNAME
	docker attach $APPNAME

else
	hl "Creating"

	mkdir -p "$LOCAL_GH"
	chmod 700 "$LOCAL_GH"

	# Create the mount points ourselves so they belong to this user, not
	# root.  Nested bind mounts: the shared folders cover their mount points
	# inside the local config.
	mounts=(-v "$REPO_DIR":/mb-vis -v "$LOCAL_CLAUDE":/claude -v "$LOCAL_GH":/gh)
	for pair in $SHARED_DIRS; do
		src="$SHARED_CLAUDE/${pair%%:*}"
		dst="${pair#*:}"
		mkdir -p "$src" "$LOCAL_CLAUDE/$dst"
		mounts+=(-v "$src":"/claude/$dst")
	done
	for spec in ${all_mounts[@]+"${all_mounts[@]}"}; do
		echo "Mounting $spec"
		mounts+=(-v "$spec")
	done

	# The host's driver is used directly: through CDI with Podman, or the
	# NVIDIA Container Toolkit runtime with Docker.
	gpu_args=()
	if [[ "$gpu" = 1 ]]; then
		if podman; then
			gpu_args=(--device nvidia.com/gpu=all)
		else
			gpu_args=(--gpus all)
		fi
	fi

	x11_args=()
	if [[ $x11 = 1 ]]; then
		x11_args=(-v /tmp/.X11-unix:/tmp/.X11-unix:ro -v "$LOCAL_X11":/x11:ro
			-e DISPLAY="$DISPLAY" -e XAUTHORITY=/x11/Xauthority)
	fi

	# --cpu-shares: the container's CPU weight, so that builds, test suites, and
	# software rendering in the container don't disturb live audio on the same
	# desktop.  A share under contention among sibling cgroups (see the
	# header), not a cap and not a latency guarantee.
	# Rootless Podman can only set it when systemd delegates the cpu
	# controller to the user; without that `run` would fail, so it is left
	# out with a note saying how to turn it on.
	cpu_args=()
	cpu_shares="${CPU_SHARES:-256}"
	if [[ "$cpu_shares" != 0 ]]; then
		delegated="/sys/fs/cgroup/user.slice/user-$(id -u).slice/user@$(id -u).service/cgroup.controllers"
		if [[ "$(uname)" != Linux || "$(id -u)" = 0 ]] || { [[ -r "$delegated" ]] && grep -qw cpu "$delegated"; }; then
			cpu_args=(--cpu-shares "$cpu_shares")
		else
			echo "Note: the cpu cgroup controller isn't delegated to this user, so the container"
			echo "keeps the normal CPU weight.  To delegate it (once, as root), then log in again:"
			echo "  mkdir -p /etc/systemd/system/user@.service.d"
			echo "  printf '[Service]\nDelegate=cpu cpuset io memory pids\n' > /etc/systemd/system/user@.service.d/delegate.conf"
			echo "  systemctl daemon-reload"
		fi
	fi

	# Never mount the Docker or Podman socket into the container.
	docker run --name $APPNAME -it \
		${cpu_args[@]+"${cpu_args[@]}"} \
		"${mounts[@]}" \
		${gpu_args[@]+"${gpu_args[@]}"} \
		${x11_args[@]+"${x11_args[@]}"} \
		-e CLAUDE_CONFIG_DIR=/claude \
		-e GH_CONFIG_DIR=/gh \
		-e TZ=America/Denver \
		${run_args[@]+"${run_args[@]}"} \
		$APPNAME /bin/bash
fi
