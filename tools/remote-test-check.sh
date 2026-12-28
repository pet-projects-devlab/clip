#!/usr/bin/env bash
# Checks how tools/remote-test.sh and tools/package.sh share the laptop by tools/laptop.sh: who may start beside whom, who waits, who is
# stopped.
#   tools/remote-test-check.sh ["<check name>" ...]     these checks, or all
# It runs in a container on the laptop, with stand-ins for podman, virsh and rsync, so that whatever it ends is its own.
# Exit codes: those of tools/remote-test.sh; 1 a check failed, 64 no such check.
set -uo pipefail

[ "${1-}" = --here ] || exec "$(dirname "$0")/remote-test.sh" --exec bash tools/remote-test-check.sh --here "$@"
shift
[ -e /run/.containerenv ] || { echo "The checks run only in a container." >&2; exit 64; }

root=$(mktemp -d /tmp/check-XXXXXX) && cp -r tools packaging CMakeLists.txt "$root" && cd "$root" || exit 70
# The patience before a waiting run closes the door is minutes in real life.
sed -i 's/^PATIENCE=[0-9]*/PATIENCE=2/' tools/laptop.sh
mkdir bin
cat > bin/virsh <<'S'
#!/usr/bin/env bash
cat "$HOME/machines" 2>/dev/null
exit 0
S
# "podman run" lasts as many seconds as the last word of its command says; "timing" in it asks for a second container.
# A half of a full run asks for one too, and ends with the code in the file end-<checkout>-<build>, if there is one.
cat > bin/podman <<'S'
#!/usr/bin/env bash
log() { echo "$*" >> "$HOME/log"; }
all="$*" name=${!#}
case $1 in
  ps) ls "$HOME/running" ;;
  image) [ -e "$HOME/image" ] ;;
  build) log "build"; if [ -e "$HOME/slow" ]; then sleep 61; log "step ended $?"; exit 1; fi; sleep 1; touch "$HOME/image"; log "built" ;;
  stop) [ -e "$HOME/running/$name" ] || exit 1; log "stop $(cat "$HOME/running/$name")"; rm "$HOME/running/$name" ;;
  update) [ -e "$HOME/running/$name" ] || exit 1; [[ $all =~ --cpus=([0-9]) ]]; log "update $(cat "$HOME/running/$name") ${BASH_REMATCH[1]}" ;;
  run)
    [[ $all =~ --name\ ([^ ]+) ]]; name=${BASH_REMATCH[1]}
    [[ $all =~ --cpus=([0-9]) ]]; cpus=${BASH_REMATCH[1]}
    [[ $all =~ work/([^/]+)/src ]]; key=${BASH_REMATCH[1]}
    seconds=${all##* } part=start
    case $all in
      *--alone) part=alone seconds=2 ;;
      *--build-inside*) part=package seconds=2; mkdir -p "$HOME/clip-test/work/$key/out/new"; echo x > "$HOME/clip-test/work/$key/out/new/clip_new.deb" ;;
      */packaging/check.sh*) part=check seconds=1 ;;
      *--half)
        [[ $all =~ --in-container\ ([a-z]+) ]]; part=${BASH_REMATCH[1]} seconds=2
        ends=$(cat "$HOME/end-$key-$part" 2>/dev/null)
        [ "${ends:-0}" -ge 125 ] || { mkdir -p "$HOME/clip-test/work/$key/build/alone"; echo x > "$HOME/clip-test/work/$key/build/alone/$part"; } ;;
      *--full) seconds=2 ;;
      *timing*) mkdir -p "$HOME/clip-test/work/$key/build/alone"; echo x > "$HOME/clip-test/work/$key/build/alone/debug" ;;
    esac
    [[ $name =~ ^clip-run-[0-9]+$ ]] && [ ! -e "$HOME/running/$name" ] || exit 125
    echo "$key" > "$HOME/running/$name"
    log "$part $key $cpus"
    [[ $all =~ --timeout=([0-9]+) ]]; echo "${BASH_REMATCH[1]-none}" >> "$HOME/limits"
    for ((i = 0; i < seconds * 10; i++)); do [ -e "$HOME/running/$name" ] || exit 137; sleep 0.1; done
    rm "$HOME/running/$name"; log "end $key"; exit "${ends:-0}" ;;
esac
S
cat > bin/rsync <<'S'
#!/usr/bin/env bash
to=${!#} from=${*: -2:1}
[ -d "$to" ] && find "$to" -mindepth 1 -delete && cp -r "$from." "$to"
S
# "sleep 61" is the step of an image build; its process namespace looks like one of its own.
cat > bin/readlink <<'S'
#!/usr/bin/env bash
if [[ $1 =~ ^/proc/([0-9]+)/ns/pid$ ]] && grep -qz '^61$' "/proc/${BASH_REMATCH[1]}/cmdline" 2>/dev/null; then echo another; else exec /usr/bin/readlink "$@"; fi
S
chmod +x bin/*
PATH=$root/bin:$PATH
for stand_in in podman virsh rsync readlink; do
  [ "$(command -v $stand_in)" = "$root/bin/$stand_in" ] || { echo "No stand-in for $stand_in." >&2; exit 70; }
done

fresh() { HOME=$(mktemp -d "$root/home-XXXXXX"); mkdir -p "$HOME"/{running,clip-test/work}; touch "$HOME/image" "$HOME/log"; }
run() {                      # run <checkout> <what...>: start it in the background, as ssh would
  local key=$1 stage; shift
  stage=$(mktemp -d "$HOME/clip-test/work/.upload-XXXXXX"); cp -r "$root/tools" "$stage"
  (bash "$stage/tools/remote-test.sh" --on-laptop "$key" "$stage" debug "$@" > "$HOME/$key.out" 2>&1; echo $? > "$HOME/$key.rc") 2>/dev/null &
  caller_of[$key]=$! started[$key]=$(start_time "$!")
}
run_packages() {             # run_packages <checkout> <system:release>: the same for tools/package.sh; its results are called <checkout>-package
  local key=$1 stage; shift
  stage=$(mktemp -d "$HOME/clip-test/work/.upload-XXXXXX"); cp -r "$root"/{tools,packaging,CMakeLists.txt} "$stage"
  (bash "$stage/tools/package.sh" --on-laptop "$key" "$stage" state "" "" 1 "" build "$@" > "$HOME/$key-package.out" 2>&1
    echo $? > "$HOME/$key-package.rc") 2>/dev/null &
}
declare -A caller_of started
start_time() { [[ ${1-} =~ ^[0-9]+$ ]] && sed 's/.*) //' "/proc/$1/stat" 2>/dev/null | cut -d' ' -f20; }
close_connection() {         # close_connection <checkout>: end the shell that stands for ssh, if it is still the noted one
  local process=${caller_of[$1]-} noted=${started[$1]-}
  [[ $process =~ ^[0-9]+$ ]] && [ "$process" -gt 1 ] && [ -n "$noted" ] && [ "$(start_time "$process")" = "$noted" ] ||
    { echo "  not the process that was started for $1"; return 1; }
  kill "$process"
}
until_true() { local i; for ((i = 0; i < 150; i++)); do eval "$1" && return; sleep 0.1; done; echo "  never: $1"; return 1; }
seen() { until_true "grep -qx '$1' \$HOME/log"; }           # a line of the log
code() { until_true "[ -s \$HOME/$1.rc ]" && [ "$(cat "$HOME/$1.rc")" = "$2" ] || { echo "  $1: not code $2 but $(cat "$HOME/$1.rc" 2>/dev/null)"; return 1; }; }
never() { ! grep -q "$1" "$HOME/log" || { echo "  unexpected: $1"; return 1; }; }
order() {                    # order <line> <line> ...: the first time each appears
  local last=0 at line
  for line; do
    at=$(grep -nxm1 "$line" "$HOME/log" | cut -d: -f1)
    [ "${at:-0}" -gt $last ] || { echo "  not in this order: $*"; return 1; }
    last=$at
  done
}

checks=("three at once" "same checkout" "old script" "beside other projects" "with a Clip machine" "foreign clip container" "pause" "closed connection"
  "image build" "pause in an image build" "signals only its own"
  "timing alone" "timing gets its turn" "machine starts in between"
  "full run in two halves" "second half waits" "failed and cut halves" "pause in the second half"
  "Laptop is paused or busy" "packages beside a test run" "time limit")
check() {
  case $1 in
    "three at once")         # 4 for a lone run, 3 for each of several; the fourth finds no place
      run a "plain 5"; seen "start a 4" && run b "plain 4" && seen "start b 3" && seen "update a 3" &&
        run c "plain 3" && seen "start c 3" && run d "plain 1" && code d 76 && code a 0 && code b 0 && code c 0 && never "stop\|start d" ;;
    "same checkout")
      run a "plain 3"; seen "start a 4" && cp "$HOME/log" "$HOME/before" && run a "plain 1" && code a 76 &&
        seen "end a" && [ "$(grep -c start "$HOME/log")" = 1 ] ;;
    "old script")            # it locks this file for itself and refuses beside any clip-* container
      flock "$HOME/clip-test/lock" sleep 2 & i=$!; sleep 0.5
      run a "plain 1"; code a 76 && wait $i; run b "plain 2"; seen "start b 4" &&
        ! flock -n "$HOME/clip-test/lock" true && ls "$HOME/running" | grep -q ^clip- && code b 0 && flock -n "$HOME/clip-test/lock" true ;;
    "beside other projects") # their machines and containers count for nothing, and are not touched
      echo punto-kde-arch > "$HOME/machines"; echo x > "$HOME/running/punto-build"
      run a "plain 4"; seen "start a 4" && run b "plain 2" && seen "start b 3" && code a 0 && code b 0 &&
        never "stop" && [ -e "$HOME/running/punto-build" ] ;;
    "with a Clip machine")
      echo clip-kde-fedora > "$HOME/machines"
      run a "plain 4"; seen "start a 3" && run b "plain 3" && seen "start b 3" && run c "plain 1" && code c 76 && code a 0 && code b 0 ;;
    "foreign clip container") # started by hand, so nobody knows how many processors it uses
      echo x > "$HOME/running/clip-trial"; run a "plain 1"; code a 76 && never "start\|stop" ;;
    "pause")
      run a "plain 9"; run b "plain 9"; seen "start a [34]" && seen "start b [34]" || return
      touch "$HOME/clip-test/PAUSE"; code a 75 && code b 75 && seen "stop a" && seen "stop b" && run c "plain 1" && code c 75 && never "start c" ;;
    "closed connection")
      run a "plain 9"; seen "start a 4" && run b "plain 3" && seen "start b 3" || return
      close_connection a && seen "stop a" && code b 0 && never "stop b" && until_true '[ -z "$(ls $HOME/running)" ]' ;;
    "image build")
      rm "$HOME/image"; run a "plain 1"; run b "plain 1"; code a 0 && code b 0 && [ "$(grep -c '^build$' "$HOME/log")" = 1 ] ;;
    "pause in an image build") # its step is ended, podman ends by itself, and the same command of somebody else goes on
      local other; sleep 61 & other=$!
      rm "$HOME/image"; touch "$HOME/slow"; run a "plain 1"; seen build; sleep 1; touch "$HOME/clip-test/PAUSE"
      until_true '[ -s "$HOME/a.rc" ]'; code a 75 && seen "step ended 137" && never "built\|start" &&
        { kill -0 "$other" || { echo "  somebody else's process was ended"; return 1; }; } && kill "$other" ;;
    "signals only its own")  # nothing, itself, the first process, no number, a list, and somebody else's process
      local functions other target
      functions=$(sed -n '/^parent() {/,/^}/p; /^end_own() {/,/^}/p' "$root/tools/laptop.sh")
      sleep 30 & other=$!
      for target in "" 1 self -1 "$other $other" "$other"; do
        bash -c "$functions"'
          [ "$1" != self ] || set -- $$
          end_own TERM "$1"; exit 7' - "$target"; [ $? = 7 ] || { echo "  signalled: $target"; return 1; }
      done
      kill -0 "$other" || { echo "  somebody else's process was ended"; return 1; }
      bash -c "$functions"'
        sleep 30 & end_own TERM $!; wait $!; [ $? = 143 ]' || { echo "  its own process goes on"; return 1; }
      kill "$other" ;;
    "timing alone")          # a waits for b, c waits for a
      run a "timing 1"; seen "start a 4" && run b "plain 3" && seen "start b 3" && seen "alone a 4" && run c "plain 1" &&
        code a 0 && code c 0 && code b 0 && order "start a 4" "end b" "alone a 4" "start c [34]" &&
        [ "$(grep -c update "$HOME/log")" = 1 ] ;;
    "timing gets its turn")  # runs that never stop coming do not keep it out
      run a "timing 1"; run b0 "plain 3"; local i
      for i in {1..9}; do sleep 1; run "b$i" "plain 3"; done
      seen "alone a 4" && until_true '[ "$(ls $HOME/*.rc | wc -l)" = 11 ]' && code a 0 &&
        [ -n "$(sed -n '/^alone a/,$p' "$HOME/log" | grep '^start b')" ] ;;
    "machine starts in between")
      run a "timing 2"; seen "start a 4"; echo clip-kde-fedora > "$HOME/machines"; seen "alone a 3" && code a 0 ;;
    "Laptop is paused or busy") # as for a test run: no package is built, and there is none in the folder
      run a "plain 4"; run b "plain 4"; run c "plain 4"; seen "start a [34]" && seen "start b [34]" && seen "start c [34]" || return
      run_packages d debian:13; code d-package 76 || return
      touch "$HOME/clip-test/PAUSE"; run_packages e debian:13; code e-package 75 && never "package\|check" &&
        [ -z "$(find "$HOME/clip-test/dist" -name '*.deb')" ] ;;
    "packages beside a test run") # of the same checkout, too
      run a "plain 6"; seen "start a 4" && run_packages a debian:13 && seen "package a-package-debian-13 3" &&
        seen "check a-package-debian-13 [34]" && code a-package 0 && code a 0 &&
        [ "$(find "$HOME/clip-test/dist" -name '*.deb' | wc -l)" = 1 ] ;;
    "full run in two halves") # each with a container and a limit of its own; what runs alone follows once
      run a --full; code a 0 && order "debug a 4" "release a 4" "alone a 4" && [ "$(grep -c "a 4" "$HOME/log")" = 3 ] &&
        [ "$(ls "$HOME/clip-test/work/a/build/alone")" = $'debug\nrelease' ] ;;
    "second half waits")     # two others fill what is left beside a machine; the run must not give up halfway
      run a --full; seen "debug a 4" && run b "plain 5" && seen "start b 3" && run c "plain 5" && seen "start c 3" || return
      echo clip-kde-fedora > "$HOME/machines"
      code a 0 && order "debug a 4" "end [bc]" "release a 3" "alone a 3" ;;
    "failed and cut halves") # release runs in any case; a cut half has no result, whatever the other says
      echo 1 > "$HOME/end-a-debug"; echo 255 > "$HOME/end-b-debug"; echo 2 > "$HOME/end-c-debug"; echo 255 > "$HOME/end-c-release"
      run a --full; run b --full; run c --full
      code a 1 && code b 70 && code c 70 && seen "release a [34]" && seen "release b [34]" && seen "release c [34]" &&
        seen "alone a 4" && seen "alone b 4" &&
        grep -q "debug: 1, release: 0" "$HOME/a.out" && grep -q "debug: 70, release: 0" "$HOME/b.out" && grep -q "debug: 2, release: 70" "$HOME/c.out" ;;
    "pause in the second half")
      run a --full; seen "release a 4" && touch "$HOME/clip-test/PAUSE" && code a 75 && seen "stop a" && never "alone" ;;
    "time limit")            # 45 minutes for every container, of tests and of packages; who is cut is told so
      echo 255 > "$HOME/end-a-debug"; run a --full; run_packages b debian:13; code a 70 && code b-package 0 &&
        [ "$(sort -u "$HOME/limits")" = 2700 ] && grep -q "limit of 45 minutes (code 255)" "$HOME/a.out" ;;
    *) echo "No such check: $1" >&2; exit 64 ;;
  esac
}

[ $# -gt 0 ] || set -- "${checks[@]}"
# Each check has a folder of its own and mostly waits, so all go on at the same time.
number=0
for name; do
  number=$((number + 1))
  (
    fresh
    if check "$name"; then echo "passed: $name"; rc=0; else
      rc=$?; echo "FAILED: $name"; sed 's/^/    /' "$HOME/log"; tail -n 3 "$HOME"/*.out | sed 's/^/    /'
    fi
    touch "$HOME/clip-test/PAUSE"; wait    # what a failed check left ends here
    exit $rc
  ) > "$root/result-$number" 2>&1 &
  pids[number]=$!
done
failed=0
for ((i = 1; i <= number; i++)); do
  wait "${pids[i]}" || { rc=$?; [ $rc = 64 ] && failed=64 || failed=${failed/#0/1}; }
  cat "$root/result-$i"
done
exit $failed
