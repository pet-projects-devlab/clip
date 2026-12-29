#!/usr/bin/env bash
# Build and test this checkout in the Debian 13 container on the laptop.
#   tools/remote-test.sh "<test name>" ["<another>" ...]   build with sanitizers, run exactly these tests
#   tools/remote-test.sh --release "<test name>" ...       the same in the optimised build
#   tools/remote-test.sh --full                            build and run every test in both builds, each in a container of its own
#   tools/remote-test.sh --exec <command...>               any command in the container (in /src, read-only)
#   tools/remote-test.sh --shell <name> "<test name>" ...  tests of the GNOME extension in the image of another system,
#   tools/remote-test.sh --shell <name> --full | --exec <command...>   without a build; <name>: ubuntu2604 or fedora45
# The laptop: CLIP_TEST_HOST, else the first line of the git-ignored tools/remote-test.local, else the ssh
# alias clip-test-host. It is an ssh host alias, or ssh arguments such as "-i KEY -o IdentitiesOnly=yes USER@HOST".
# Exit codes: 0 passed, 1 tests failed (or no such test), 2 build failed, 64 wrong usage,
# 69 the laptop does not answer, 70 the container failed, 75 paused, 76 no place is free now.
# After 69, 70, 75 and 76 there is no test result. --exec returns the command's own code.
# Up to three runs of different checkouts go on at once. Tests that need the laptop for themselves
# follow in a second container, which waits until no other run is active; new runs wait while it works.
# tools/remote-test-check.sh checks these rules.
set -uo pipefail
SCRIPT=tools/remote-test.sh                # where the repository keeps this script
RECIPE=tools/remote-test.Containerfile     # and the image recipe
IMAGE=localhost/clip-debian13
. "$(dirname "$0")/laptop.sh" || exit 70

container() {                # container first|later|alone <what...>: take a place, run it in a container, give the place back
  local when=$1 rc; shift
  in_place "$when" --pull=never --network=none --userns=keep-id --tmpfs /tmp:mode=1777 \
    -v "$work/src:/src:ro" -v "$work/build:/build" -v "$BASE/ccache:/ccache" -w /src \
    "$IMAGE:$tag" bash "/src/$SCRIPT" --in-container "$variant" "$@"; rc=$?
  [ $rc -lt 125 ] || { [ "$1" = --exec ] && [ $rc != 255 ]; } ||
    { say "the container failed or reached the limit of $LONGEST_RUN minutes (code $rc)"; return 70; }
  return $rc
}

on_laptop() {                # on_laptop <checkout key> <uploaded tree> <variant> <what...>
  local key=$1 variant=$3 cpus=2 tag rc place= when=first name=clip-run-$$ alone=; stage=$2; shift 3
  case $variant in shell-*) IMAGE=localhost/clip-$variant RECIPE=tools/$variant.Containerfile ;; esac
  local work=$BASE/work/$key
  trap 'rm -rf "$stage"' EXIT
  caller=$(parent $$)
  receive "$work" "$stage" || return

  # What stopped performance runs left.
  find "$work/build" -maxdepth 4 -type d -name 'performance-??????' -exec rm -rf {} +
  rm -rf "$work/build/alone"

  tag=$(sha256sum "$work/src/$RECIPE" | cut -c1-12)
  need_image "$IMAGE:$tag" "$work/src/$RECIPE" || return

  # Both builds together would not fit into the time limit of one container.
  local half code result=
  if [ "$variant $1" = "debug --full" ]; then
    rc=0
    for half in debug release; do
      variant=$half; container $when --half; code=$?; when=later
      case $code in 75 | 76) return $code ;; esac
      result+="${result:+, }$half: $code"
      [ $code -le $rc ] || rc=$code        # the worst: 70 no result, 2 build failed, 1 tests failed
    done
    say "$result"
  else
    container $when "$@"; rc=$?
  fi
  # Tests that need the laptop for themselves: the containers before have listed them, unless a build failed.
  if [ -d "$work/build/alone" ] && { [ $rc -le 2 ] || [ -n "$result" ]; }; then
    container alone --alone; code=$?
    case $code in 75 | 76) return $code ;; esac
    [ $code -le $rc ] || rc=$code
  fi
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

in_session() {               # in_session <variant> --half | --alone | <test name...>; --half: every test of this build
  local variant=$1 rc=0 list; shift
  if [ "$1" = --alone ]; then
    for list in /build/alone/*; do
      echo "=== ${list##*/}, tests that run alone"
      test_group "/build/${list##*/}" "$list" 0 || rc=1
    done
    return $rc
  fi
  [ "$1" = --half ] || { build_and_test "$variant" "$@"; return; }
  echo "=== $variant"
  build_and_test "$variant" || { rc=$?; echo "=== $variant FAILED" >&2; }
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
  # own. The window's tests follow each other. What measures speed runs alone in a second container, and so do the tests that
  # copy more than 60 MB on X11: Qt gives such a copy 5 s altogether and Clip 10 s, too little on processors that others use.
  # The list also holds tests with a limit of time inside: "Copy during a rewrite is saved" wants one rewrite done within 59 ms.
  local groups=4 rc=0 i pids=()
  grep -E 'performance|^(Copy at the limit|Oversized formatting is left out|Large picture on GNOME( is pasted)?|Hundred pastes on GNOME|X11 program with and without a late reader|Marks and limits hold on GNOME|Window does not wait for icons|Time for 63 MB|Desktop answers during slow and large copies|Small window opens fast|Small window full of pictures|Copy during a rewrite is saved|Erasing stops quickly with 100000 entries)$' $names > $names-alone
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
  [ ! -s $names-alone ] || { mkdir -p /build/alone && cp $names-alone /build/alone/$variant; } || rc=2
  return $rc
}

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

find_laptop
send_checkout "$variant" "$@"
