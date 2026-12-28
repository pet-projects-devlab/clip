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
BASE=$HOME/clip-test                       # on the laptop

PLACES=3                                   # containers at once; 1 allows no run beside another
PATIENCE=180                               # seconds a run waits for the whole laptop before nobody new gets in ahead of it
LONGEST_WAIT=3600                          # seconds

say() { echo "laptop: $*" >&2; }

# Files in $BASE/places, locked as long as something is in use. The open file is given in brackets:
#   door [4]   for a moment, by whoever looks for a place
#   queue [5]  by a run that has waited long enough for the whole laptop: nobody new gets in ahead of it
#   alone [6]  by the run that has the whole laptop
#   1, 2, ... [7]  the places, one for each container; the file holds the process number of its user
#   image-... [3]  by the run that builds this image
# Also locked: work/<checkout>/lock [8], one run per checkout; lock [9], shared by all runs. Older versions of this script
# want that one for themselves, so they and this one never run at the same time.
unlocked() { "$@" 3>&- 4>&- 5>&- 6>&- 7>&- 8>&- 9>&-; }     # podman may leave a process behind, which must hold no lock

interrupted() { [ -e "$BASE/PAUSE" ] || [ "$(parent $$)" != "$caller" ]; }

leave_place() { [ -z "$place" ] || : > "$BASE/places/$place"; place=; exec 5>&- 6>&- 7>&-; }

try_place() {                # one look, behind the door; 0: we have a place, 1: not now, 76: all places are taken
  local when=$1 i taken=0 limit=$PLACES most=4 containers machines
  for ((i = 1; i <= PLACES; i++)); do
    if [ -n "$place" ]; then
      flock -n "$BASE/places/$i" true || taken=$((taken + 1))
    else
      exec 7>>"$BASE/places/$i"
      if flock -n 7; then place=$i; else taken=$((taken + 1)); fi
    fi
  done
  [ "$when" != first ] || [ $taken -lt $PLACES ] || return 76
  exec 6>>"$BASE/places/alone"
  flock -n 6 || return 1
  if [ "$when" = alone ]; then
    [ $((SECONDS - began)) -lt $PATIENCE ] || [ -n "$queued" ] || { exec 5>>"$BASE/places/queue"; flock -n 5 && queued=1; }
    [ $taken = 0 ] || return 1
  else
    flock -n "$BASE/places/queue" true || return 1
  fi

  containers=$(unlocked podman ps --format '{{.Names}}') || { say "podman does not answer"; return 70; }
  # What other projects run does not count. If it is not certain that no machine of Clip's runs, act as if one did.
  machines=$(unlocked virsh -c qemu:///system list --name) || machines=clip-
  ! grep -q '^clip-' <<< "$machines" || { most=3; [ $limit -le 2 ] || limit=2; }
  # A container whose run was killed counts too. One started by hand may use any number of processors: nothing beside it.
  i=$(grep -c '^clip-run-' <<< "$containers"); [ "$i" -le $taken ] || taken=$i
  ! grep '^clip-' <<< "$containers" | grep -qv '^clip-run-' || taken=$PLACES
  [ "$when" != alone ] || limit=1
  [ $taken -lt $limit ] || { [ "$when" = first ] && return 76; return 1; }

  cpus=$most
  [ $taken = 0 ] || cpus=3
  [ "$when" = alone ] || exec 6>&-
  echo $$ > "$BASE/places/$place"
}

take_place() {               # take_place first|later|alone: before every start of a container; sets cpus and place
  local began=$SECONDS queued= told= rc
  while :; do
    ! interrupted || { say "paused by ~/clip-test/PAUSE, or the connection closed"; return 75; }
    exec 4>>"$BASE/places/door"; flock 4
    try_place "$1"; rc=$?
    # While we wait we hold nothing but the queue.
    [ $rc = 0 ] || { place=; exec 6>&- 7>&-; }
    exec 4>&-
    [ $rc = 1 ] || break
    [ -n "$told" ] || { told=1; say "waiting for other runs"; }
    [ $((SECONDS - began)) -lt $LONGEST_WAIT ] || { say "waited an hour in vain"; rc=76; break; }
    sleep 1
  done
  [ $rc = 0 ] || leave_place
  [ $rc != 76 ] || say "no place is free now"
  return $rc
}

others() {                   # does another run have a place?
  local file pid
  for file in "$BASE"/places/[0-9]*; do
    read -r pid < "$file" && [ "$pid" != $$ ] && kill -0 "$pid" 2>/dev/null && return
  done
  return 1
}

parent() {                   # the parent of process $1, or nothing if there is no such process
  local key value
  [[ ${1-} =~ ^[0-9]+$ ]] || return
  while read -r key value; do [ "$key" != PPid: ] || { echo "$value"; return; }; done 2>/dev/null < "/proc/$1/status"
}

end_own() {                  # end_own <signal> <process>: only a process that we started, or one started by it; else nothing
  local signal=$1 process=${2-} p=${2-}
  [ "$p" != $$ ] || return
  until [ "$p" = $$ ]; do
    [[ $p =~ ^[0-9]+$ ]] && [ "$p" -gt 1 ] || return
    p=$(parent "$p")
  done
  kill "-$signal" "$process" 2>/dev/null
}

descendants() {              # the processes below process $1, children before their parents
  local p children
  [[ ${1-} =~ ^[0-9]+$ ]] || return
  children=$(cat "/proc/$1/task/"*/children 2>/dev/null)
  for p in $children; do descendants "$p"; echo "$p"; done
}

stop() {                     # stop our container, or the image build that runs as process $1
  podman stop -t 2 "$name" >/dev/null 2>&1 && return
  # End the step inside the build, so that podman fails normally and removes its working container. When an image build is
  # stopped, the script may end the processes below its own build that lie in another process namespace, each only after
  # end_own has followed its parents up to this script. It is no search, because it begins at a number noted at the start.
  local p own theirs; own=$(readlink /proc/self/ns/pid)
  for p in $(descendants "$1"); do
    theirs=$(readlink "/proc/$p/ns/pid")
    [ -z "$own" ] || [ -z "$theirs" ] || [ "$theirs" = "$own" ] || end_own KILL "$p"
  done
  # The container may have been about to start, so ask again until podman has ended.
  for p in {1..50}; do
    kill -0 "$1" 2>/dev/null || return
    podman stop -t 2 "$name" >/dev/null 2>&1
    sleep 0.2
  done
  end_own TERM "$1"; sleep 1
  podman stop -t 2 "$name" >/dev/null 2>&1
}

watched() {                  # run a command at low priority; stop it when PAUSE appears or the caller has gone
  unlocked nice -n 15 ionice -c3 "$@" &
  local child=$!
  while kill -0 "$child" 2>/dev/null; do
    if interrupted; then
      stop "$child"
      wait "$child"
      # Last, because writing to a closed connection ends this script.
      say "stopped: PAUSE appeared or the connection closed"
      return 75
    fi
    # Several runs have 3 processors each. This fails until the container has started.
    [ $cpus -le 3 ] || [ -n "$alone" ] || ! others || ! unlocked podman update --cpus=3 "$name" >/dev/null 2>&1 || cpus=3
    sleep 0.3
  done
  wait "$child"
}

container() {                # container first|later|alone <what...>: take a place, run it in a container, give the place back
  local when=$1 alone= rc; shift
  take_place "$when" || return
  [ "$when" != alone ] || alone=1
  # core=1 keeps crashes of test programs out of the laptop's own crash handler (0 would not).
  watched podman run --rm --name "$name" --pull=never --network=none --userns=keep-id \
    --cpus=$cpus --cpu-shares=128 --memory=8g --timeout=1800 --ulimit core=1:1 --tmpfs /tmp:mode=1777 \
    -v "$work/src:/src:ro" -v "$work/build:/build" -v "$BASE/ccache:/ccache" -w /src \
    "$IMAGE:$tag" bash "/src/$SCRIPT" --in-container "$variant" "$@"; rc=$?
  leave_place
  # podman gives 255 when the time limit ends the run; ssh uses 255 for a broken connection.
  [ $rc -lt 125 ] || { [ "$1" = --exec ] && [ $rc != 255 ]; } ||
    { say "the container failed or reached the limit of 30 minutes (code $rc)"; return 70; }
  return $rc
}

on_laptop() {                # on_laptop <checkout key> <uploaded tree> <variant> <what...>
  local key=$1 variant=$3 cpus=2 tag rc place= when=first name=clip-run-$$ alone=; stage=$2; shift 3
  case $variant in shell-*) IMAGE=localhost/clip-$variant RECIPE=tools/$variant.Containerfile ;; esac
  local work=$BASE/work/$key
  trap 'rm -rf "$stage"' EXIT
  caller=$(parent $$)
  mkdir -p "$work"/{src,build} "$BASE"/{ccache,empty,places}
  exec 9>>"$BASE/lock" 8>>"$work/lock"
  flock -sn 9 || { say "a run of an older version of this script is active"; return 76; }
  flock -n 8 || { say "another run of this checkout is active"; return 76; }

  # What broken uploads and stopped performance runs left. A young upload may belong to a run that is waiting.
  find "$BASE/work" -maxdepth 1 -name '.upload-*' -mmin +60 -exec rm -rf {} +
  find "$work/build" -maxdepth 4 -type d -name 'performance-??????' -exec rm -rf {} +
  # Compare by content and give changed files the laptop's time: unchanged files are not rebuilt,
  # and neither clock differences nor old file dates can hide an edit.
  rsync -rlpc --delete "$stage/" "$work/src/" || return 70

  rm -rf "$work/build/alone"

  tag=$(sha256sum "$work/src/$RECIPE" | cut -c1-12)
  if ! unlocked podman image exists "$IMAGE:$tag"; then
    exec 3>>"$BASE/places/image-${IMAGE##*/}"
    until flock -n 3; do ! interrupted || { say "stopped while another run builds the image"; return 75; }; sleep 1; done
    if ! unlocked podman image exists "$IMAGE:$tag"; then
      take_place first || return
      [ $cpus -le 3 ] || cpus=3            # a build cannot be given less later
      say "building $IMAGE:$tag with $cpus processors"
      watched podman build --layers=false --pull=missing --cpu-period=100000 --cpu-quota=${cpus}00000 \
        --cpu-shares=128 --memory=8g -t "$IMAGE:$tag" -f "$work/src/$RECIPE" "$BASE/empty"; rc=$?
      leave_place
      [ $rc != 75 ] || return 75
      [ $rc = 0 ] || { say "the image build failed"; return 70; }
      when=later
    fi
    exec 3>&-
  fi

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
  grep -E 'performance|^(Copy at the limit|Oversized formatting is left out|Large picture on GNOME|Marks and limits hold on GNOME|Window does not wait for icons|Time for 63 MB|Desktop answers during slow and large copies|Small window opens fast|Small window full of pictures|Copy during a rewrite is saved)$' $names > $names-alone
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
