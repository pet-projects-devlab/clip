#!/usr/bin/env bash
# Build and test this checkout in the Debian 13 container on the laptop.
#   tools/remote-test.sh "<test name>" ["<another>" ...]   build with sanitizers, run exactly these tests
#   tools/remote-test.sh --release "<test name>" ...       the same in the optimised build
#   tools/remote-test.sh --full                            build and run every test in both builds
#   tools/remote-test.sh --exec <command...>               any command in the container (in /src, read-only)
#   tools/remote-test.sh --shell <name> "<test name>" ...  tests of the GNOME extension in the image of another system,
#   tools/remote-test.sh --shell <name> --full | --exec <command...>   without a build; <name>: ubuntu2604 or fedora45
# The laptop: CLIP_TEST_HOST, else the first line of the git-ignored tools/remote-test.local, else the ssh
# alias clip-test-host. It is an ssh host alias, or ssh arguments such as "-i KEY -o IdentitiesOnly=yes USER@HOST".
# Exit codes: 0 passed, 1 tests failed (or no such test), 2 build failed, 64 wrong usage,
# 69 the laptop does not answer, 70 the container failed, 75 paused, 76 another Clip run is active.
# After 69, 70, 75 and 76 nothing was tested. --exec returns the command's own code.
set -uo pipefail
SCRIPT=tools/remote-test.sh                # where the repository keeps this script
RECIPE=tools/remote-test.Containerfile     # and the image recipe
IMAGE=localhost/clip-debian13
BASE=$HOME/clip-test                       # on the laptop

say() { echo "laptop: $*" >&2; }

allowed() {                  # checked before every start; sets cpus
  [ ! -e "$BASE/PAUSE" ] || { say "paused by ~/clip-test/PAUSE"; return 75; }
  local containers machines
  containers=$(podman ps --format '{{.Names}}') || { say "podman does not answer"; return 70; }
  ! grep -q '^clip-' <<< "$containers" || { say "another clip-* container is running"; return 76; }
  # Punto has priority: 4 processors only if it is certain that nothing of Punto's runs.
  cpus=2
  machines=$(virsh -c qemu:///system list --name) && ! grep -q '^punto-' <<< "$machines" && [ -z "$containers" ] && cpus=4
  return 0
}

descendants() { local p; for p in $(pgrep -P "$1"); do echo "$p"; descendants "$p"; done; }

stop() {                     # stop our container, or the image build that runs as process $1
  podman stop -t 2 clip-run >/dev/null 2>&1 && return
  # End the step inside the build, so that podman fails normally and removes its working container.
  local p own; own=$(readlink /proc/self/ns/pid)
  for p in $(descendants "$1"); do
    [ "$(readlink "/proc/$p/ns/pid")" = "$own" ] || kill -9 "$p" 2>/dev/null
  done
  # The container may have been about to start, so ask again until podman has ended.
  for p in {1..50}; do
    kill -0 "$1" 2>/dev/null || return
    podman stop -t 2 clip-run >/dev/null 2>&1
    sleep 0.2
  done
  kill "$1"; sleep 1
  podman stop -t 2 clip-run >/dev/null 2>&1
}

watched() {                  # run a command at low priority; stop it when PAUSE appears or the caller has gone
  nice -n 15 ionice -c3 "$@" 9>&- &
  local child=$!
  while kill -0 $child 2>/dev/null; do
    if [ -e "$BASE/PAUSE" ] || [ "$(ps -o ppid= $$)" != "$caller" ]; then
      stop $child
      wait $child
      # Last, because writing to a closed connection ends this script.
      say "stopped: PAUSE appeared or the connection closed"
      return 75
    fi
    sleep 0.3
  done
  wait $child
}

on_laptop() {                # on_laptop <checkout key> <uploaded tree> <variant> <what...>
  local key=$1 variant=$3 cpus tag rc; stage=$2; shift 3
  case $variant in shell-*) IMAGE=localhost/clip-$variant RECIPE=tools/$variant.Containerfile ;; esac
  local work=$BASE/work/$key
  trap 'rm -rf "$stage"' EXIT
  caller=$(ps -o ppid= $$)
  exec 9>"$BASE/lock"
  flock -n 9 || { say "another Clip run is active"; return 76; }

  mkdir -p "$work"/{src,build} "$BASE"/{ccache,empty}
  # What broken uploads and stopped performance runs left. A young upload may belong to a run that is waiting.
  find "$BASE/work" -maxdepth 1 -name '.upload-*' -mmin +60 -exec rm -rf {} +
  find "$work/build" -maxdepth 4 -type d -name 'performance-??????' -exec rm -rf {} +
  # Compare by content and give changed files the laptop's time: unchanged files are not rebuilt,
  # and neither clock differences nor old file dates can hide an edit.
  rsync -rlpc --delete "$stage/" "$work/src/" || return 70

  tag=$(sha256sum "$work/src/$RECIPE" | cut -c1-12)
  if ! podman image exists "$IMAGE:$tag"; then
    allowed || return
    say "building $IMAGE:$tag with $cpus processors"
    watched podman build --layers=false --pull=missing --cpu-period=100000 --cpu-quota=${cpus}00000 \
      --cpu-shares=128 --memory=8g -t "$IMAGE:$tag" -f "$work/src/$RECIPE" "$BASE/empty"; rc=$?
    [ $rc != 75 ] || return 75
    [ $rc = 0 ] || { say "the image build failed"; return 70; }
  fi

  allowed || return
  # core=1 keeps crashes of test programs out of the laptop's own crash handler (0 would not).
  watched podman run --rm --name clip-run --pull=never --network=none --userns=keep-id \
    --cpus=$cpus --cpu-shares=128 --memory=8g --timeout=1800 --ulimit core=1:1 --tmpfs /tmp:mode=1777 \
    -v "$work/src:/src:ro" -v "$work/build:/build" -v "$BASE/ccache:/ccache" -w /src \
    "$IMAGE:$tag" bash "/src/$SCRIPT" --in-container "$variant" "$@"; rc=$?
  # podman gives 255 when the time limit ends the run; ssh uses 255 for a broken connection.
  [ $rc -lt 125 ] || { [ "$1" = --exec ] && [ $rc != 255 ]; } ||
    { say "the container failed or reached the limit of 30 minutes (code $rc)"; return 70; }
  return $rc
}

in_container() {             # in_container <variant> <what...>
  export HOME=/tmp/home XDG_RUNTIME_DIR=/tmp/runtime
  # The address sanitizer would lower the core limit from 1 to 0, and crashes would reach the laptop again.
  export ASAN_OPTIONS=disable_coredump=0
  mkdir -p "$HOME"; mkdir -pm 700 "$XDG_RUNTIME_DIR"
  [ "$2" != --exec ] || { shift 2; exec "$@"; }
  case $1/$2 in
    shell-*/--full) exec gnome/tests/run-shell.sh --all ;;
    shell-*) shift; exec gnome/tests/run-shell.sh --tests "$@" ;;
  esac
  # Test discovery starts the test programs during the build, so the build needs the display too.
  exec dbus-run-session -- xvfb-run -a bash "$0" --in-session "$@"
}

in_session() {               # in_session <variant> --full | <test name...>
  local variant=$1 rc=0; shift
  [ "$1" = --full ] || { build_and_test "$variant" "$@"; return; }
  for variant in debug release; do
    echo "=== $variant"
    build_and_test $variant || { rc=$?; echo "=== $variant FAILED" >&2; }
  done
  return $rc
}

build_and_test() {           # build_and_test <variant> [<test name...>]: these tests, or all
  local variant=$1 dir=/build/$1 missing; shift
  if [ /src/CMakePresets.json -nt $dir/configured ]; then
    cmake -S /src --preset "$variant" -B "$dir" && touch $dir/configured || return 2
  fi
  # -k 0: one run shows the errors of all files.
  cmake --build "$dir" -j "$(nproc_allowed)" -- -k 0 || return 2
  local all=/tmp/$variant-all names=/tmp/$variant-names
  names_of() { ctest --test-dir "$dir" -N "$@" | sed -n 's/^ *Test *#[0-9]*: //p' | sort; }
  names_of > $all
  if [ $# -gt 0 ]; then
    printf '%s\n' "$@" | sort -u > $names
    missing=$(comm -13 $all $names)
    [ -z "$missing" ] || { printf 'No such test:\n%s\n' "$missing" >&2; return 1; }
  else
    cp $all $names
  fi

  # The recorder's tests mostly wait, so they run side by side, each group with a display, a bus and folders of its
  # own. The window's tests follow each other. What measures speed runs alone at the end, and so do the tests that
  # copy more than 60 MB on X11: Qt gives such a copy 5 s altogether and Clip 10 s, too little on processors that others use.
  local groups=4 rc=0 i pids=()
  grep -E 'performance|^(Copy at the limit|Oversized formatting is left out|Large picture on GNOME|Marks and limits hold on GNOME|Window does not wait for icons|Time for 63 MB|Desktop answers during slow and large copies|Small window opens fast|Small window full of pictures)$' $names > $names-alone
  names_of -L recorder | comm -12 - $names | comm -23 - $names-alone > $names-recorder
  names_of -L gnome | comm -12 - $names | comm -23 - $names-alone > $names-gnome
  comm -23 $names $names-recorder | comm -23 - $names-gnome | comm -23 - $names-alone > $names-0
  for ((i = 1; i <= groups; i++)); do awk "NR % $groups == $i - 1" $names-recorder > $names-$i; done
  # Each test in GNOME Shell starts its own, which needs much processor time, so they follow the recorder's groups.
  for i in 1 2 3; do awk "NR % 3 == $i - 1" $names-gnome > $names-$((groups + i)); done
  for ((i = 0; i <= groups + 3; i++)); do
    [ $i != $((groups + 1)) ] || for pid in "${pids[@]:1}"; do wait "$pid"; done
    [ -s $names-$i ] || continue
    test_group "$dir" $names-$i $i > $names-$i.log 2>&1 &
    pids[i]=$!
  done
  for i in "${!pids[@]}"; do
    wait "${pids[i]}" || rc=1
    cat $names-$i.log
  done
  [ ! -s $names-alone ] || test_group "$dir" $names-alone 0 || rc=1
  return $rc
}

nproc_allowed() { awk '{print int($1/$2)}' /sys/fs/cgroup/cpu.max; }

test_group() {               # test_group <build folder> <file with test names> <number of the group>
  local home=/tmp/group-$3
  mkdir -p "$home"; mkdir -pm 700 "$home/runtime"
  HOME=$home XDG_RUNTIME_DIR=$home/runtime dbus-run-session -- xvfb-run -n $((100 + $3)) bash -c '
    # Window activation and shortcuts need a window manager. While it starts it may lose a window that is opened.
    openbox --startup "touch $HOME/openbox" >/dev/null 2>&1 &
    for ((i = 0; i < 100; i++)); do [ -e "$HOME/openbox" ] && break; sleep 0.1; done
    ctest --test-dir "$1" --timeout 300 --output-on-failure --no-tests=error --tests-from-file "$2"' - "$1" "$2"
}

case ${1-} in
  --on-laptop) shift; on_laptop "$@"; exit ;;
  --in-container) shift; in_container "$@"; exit ;;
  --in-session) shift; in_session "$@"; exit ;;
esac

usage() { sed -n '2,/^set /{/^#/p}' "$0" >&2; exit 64; }
variant=debug
case ${1-} in
  --release) variant=release; shift ;;
  --shell) variant=shell-${2-}; [ -r "$(dirname "$0")/$variant.Containerfile" ] || usage; shift 2 ;;
esac
case ${1-} in
  --exec) [ $# -ge 2 ] || usage ;;
  --full) [ $# = 1 ] && [ $variant != release ] || usage ;;
  *) [ $# -ge 1 ] || usage
     for name; do case $name in '' | -* | *$'\n'*) usage ;; esac; done ;;
esac

top=$(git rev-parse --show-toplevel) && cd "$top" || exit 64
host=${CLIP_TEST_HOST-}
[ -n "$host" ] || { [ -r tools/remote-test.local ] && read -r host < tools/remote-test.local; }
host=${host:-clip-test-host}
key=$(basename "$top" | tr -c 'A-Za-z0-9\n' -)-$(printf %s "$top" | sha256sum | cut -c1-8)

# Tracked and untracked files as they are on disk now, without ignored and deleted ones.
comm -z23 <(git ls-files -coz --exclude-standard | sort -zu) <(git ls-files -dz | sort -zu) |
  tar -cz --no-recursion --null -T - |
  ssh $host -o BatchMode=yes -o ConnectTimeout=8 -o ServerAliveInterval=5 -o ServerAliveCountMax=3 \
    "cd && mkdir -p clip-test/work && if [ -e clip-test/PAUSE ]; then echo 'laptop: paused by ~/clip-test/PAUSE' >&2; exit 75; fi
     s=\$(mktemp -d ~/clip-test/work/.upload-XXXXXX) && tar -xzmf - -C \$s && exec bash \$s/$SCRIPT --on-laptop $key \$s$(printf ' %q' "$variant" "$@")"
rc=${PIPESTATUS[2]}
[ $rc != 255 ] || { echo "The laptop does not answer, or the connection broke: no test result." >&2; rc=69; }
exit $rc
