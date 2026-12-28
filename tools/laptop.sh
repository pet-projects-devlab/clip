# What tools/remote-test.sh and tools/package.sh share: the rules for using the laptop.
# Read by both, on the workstation and on the laptop, where it is part of the uploaded checkout.
# tools/remote-test-check.sh checks it.
# On the laptop these variables of the caller are used: name (of the container), cpus, place, when, alone, caller.
BASE=$HOME/clip-test                       # on the laptop

PLACES=3                                   # containers at once; 1 allows no run beside another
PATIENCE=180                               # seconds a run waits for the whole laptop before nobody new gets in ahead of it
LONGEST_WAIT=3600                          # seconds
LONGEST_RUN=45                             # minutes one container may take, build included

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

in_place() {                 # in_place first|later|alone <options, image and command of podman run>: take a place, run, give it back
  local when=$1 alone= rc; shift
  take_place "$when" || return
  [ "$when" != alone ] || alone=1
  # core=1 keeps crashes of test programs out of the laptop's own crash handler (0 would not).
  watched podman run --rm --name "$name" --cpus=$cpus --cpu-shares=128 --memory=8g --timeout=$((LONGEST_RUN * 60)) --ulimit core=1:1 "$@"; rc=$?
  leave_place
  # podman gives 255 when the time limit ends the run; ssh uses 255 for a broken connection.
  return $rc
}

need_image() {               # need_image <image:tag> <recipe> [<options of podman build>]: build it if it does not exist
  local image=$1 recipe=$2 rc lock; shift 2
  ! unlocked podman image exists "$image" || return 0
  lock=${image##*/}
  exec 3>>"$BASE/places/image-${lock%%:*}"
  until flock -n 3; do ! interrupted || { say "stopped while another run builds the image"; return 75; }; sleep 1; done
  if ! unlocked podman image exists "$image"; then
    take_place "$when" || return
    [ $cpus -le 3 ] || cpus=3            # a build cannot be given less later
    say "building $image with $cpus processors"
    watched podman build --layers=false --pull=missing --cpu-period=100000 --cpu-quota=${cpus}00000 \
      --cpu-shares=128 --memory=8g "$@" -t "$image" -f "$recipe" "$BASE/empty"; rc=$?
    leave_place
    [ $rc != 75 ] || return 75
    [ $rc = 0 ] || { say "the image build failed"; return 70; }
    when=later
  fi
  exec 3>&-
}

receive() {                  # receive <work folder> <uploaded checkout>: lock the folder and bring its src up to date
  local work=$1 stage=$2
  mkdir -p "$work"/{src,build} "$BASE"/{ccache,empty,places}
  exec 9>>"$BASE/lock" 8>>"$work/lock"
  flock -sn 9 || { say "a run of an older version of this script is active"; return 76; }
  flock -n 8 || { say "another run of this checkout is active"; return 76; }
  # What broken uploads left. A younger one may belong to a run that goes on: all packages together can take hours.
  find "$BASE/work" -maxdepth 1 -name '.upload-*' -mmin +1440 -exec rm -rf {} +
  # Compare by content and give changed files the laptop's time: unchanged files are not rebuilt,
  # and neither clock differences nor old file dates can hide an edit.
  rsync -rlpc --delete "$stage/" "$work/src/" || return 70
}

find_laptop() {              # sets host, and key, the name of this checkout on the laptop; goes to the top of the checkout
  local top
  top=$(git rev-parse --show-toplevel) && cd "$top" || exit 64
  host=${CLIP_TEST_HOST-}
  [ -n "$host" ] || { [ -r tools/remote-test.local ] && read -r host < tools/remote-test.local; }
  host=${host:-clip-test-host}
  key=$(basename "$top" | tr -c 'A-Za-z0-9\n' -)-$(printf %s "$top" | sha256sum | cut -c1-8)
}

send_checkout() {            # send_checkout <arguments...>: run $SCRIPT --on-laptop <key> <uploaded checkout> <arguments...> there
  local rc
  # Tracked and untracked files as they are on disk now, without ignored and deleted ones.
  comm -z23 <(git ls-files -coz --exclude-standard | sort -zu) <(git ls-files -dz | sort -zu) |
    tar -cz --no-recursion --null -T - |
    ssh $host -o BatchMode=yes -o ConnectTimeout=8 -o ServerAliveInterval=5 -o ServerAliveCountMax=3 \
      "cd && mkdir -p clip-test/work && if [ -e clip-test/PAUSE ]; then echo 'laptop: paused by ~/clip-test/PAUSE' >&2; exit 75; fi
       s=\$(mktemp -d ~/clip-test/work/.upload-XXXXXX) && tar -xzmf - -C \$s && exec bash \$s/$SCRIPT --on-laptop $key \$s$(printf ' %q' "$@")"
  rc=${PIPESTATUS[2]}
  [ $rc != 255 ] || { echo "The laptop does not answer, or the connection broke: no result." >&2; rc=69; }
  return $rc
}

# In a container: how many processors it has.
nproc_allowed() { awk '{print int($1/$2)}' /sys/fs/cgroup/cpu.max; }
