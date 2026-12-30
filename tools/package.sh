#!/usr/bin/env bash
# Build and check the packages of Clip, each in containers of its own system on the laptop.
#   tools/package.sh <system>[:<release>] ...   these systems, for example: debian leap:16.0; the names are in packaging/systems
#   tools/package.sh all                        every system that belongs into the folder
#   tools/package.sh --folder                   put the folder together that is handed over, from what was built from this commit
#   tools/package.sh --still-fits               does the package of the newest folder still work on the systems whose Qt and GNOME can change?
#   tools/package.sh --still-fits --played      the same with a package that does not fit Fedora: it must be noticed, so this ends with 1
#   tools/package.sh --exec <system>[:<release>] <command...>   any command in the bare image, as root and with network
# Options before that: --as <version>     another version, for tests
#                      --revision <n>     a package built again without a change of Clip: 2, 3 ...
#                      --refresh          build the images of systems without releases anew; "all" does so on a committed state
# Results lie on the laptop in ~/clip-test/dist/clip-<version>[-test]/ and stay there. "-test": from uncommitted changes, or
# with --as; not to be handed over.
# Each check prints "PASS: <scenario>" or "FAIL: <scenario>". Exit codes: 0 every check passed, 1 a check failed,
# otherwise those of tools/remote-test.sh. Places, limits and PAUSE file are those of the test runs (tools/laptop.sh).
#
# When --still-fits reports that a package no longer fits:
#   1. git checkout the tag of the release; tools/package.sh --refresh --revision <n+1> <system>
#      If only Arch fails, build "arch" too; install.sh prefers its file there.
#   2. tools/package.sh --folder is for a whole release; for one system put the new file into the folder, take out the old one,
#      and renew SHA256SUMS.
#   3. Tell the users of that system. If the build fails, it is a fault to repair in a change.
# When it reports a GNOME that the extension does not name, a new build does not help: gnome/README.md.
set -uo pipefail
SCRIPT=tools/package.sh
. "$(dirname "$0")/laptop.sh" || exit 70

MAINTAINER='Pet Projects DevLab <pet.projects@devlab.by>'
PACKAGES='/packages/Пакеты для проверки'         # in the containers; 0.0.1/ and new/ hold one file each

usage() { sed -n '2,/^set /{/^#/p}' "$0" >&2; exit 64; }

# ----- on both computers

table() { sed 's/#.*//; /^ *$/d' "$(dirname "$0")/../packaging/systems"; }

find_system() {              # find_system <name> <release or nothing>: sets system, release, image, recipe, container, part, moves, words
  local wanted=$2 line
  while read -r system release image recipe container part moves words; do
    [ "$release" != - ] || release=
    [ "$system" = "$1" ] || continue
    # Another release of the system uses the same line.
    [ -z "$wanted" ] || [ "$release" = "$wanted" ] || ! table | grep -Eq "^$1 +$wanted " || continue
    [ -z "$wanted" ] || { [ -n "$release" ] || return 1; release=$wanted; }
    image=${image//@/$release} words=${words//@/$release}
    return
  done < <(table)
  return 1
}

project_version() { sed -n 's/^project(Clip VERSION \([0-9.]*\).*/\1/p' "$1/CMakeLists.txt"; }

# ----- on the laptop

step() {                     # step <options, image and command of podman run>: one container; 0, 1 failed check, 2 failed build, 70, 75, 76
  local rc
  touch "$stage"             # runs of checkouts with an older laptop.sh remove uploads after an hour
  in_place "$when" "$@"; rc=$?
  when=later                 # the next one waits for a place
  case $rc in 0 | 1 | 2 | 70 | 75 | 76) return $rc ;; esac
  say "the container failed or reached the limit of $LONGEST_RUN minutes (code $rc)"; return 70
}

cache() {                    # the options that keep the downloads of the package manager
  local folder
  case $recipe/$container in
    debian/*) folder=/var/cache/apt/archives ;;
    rpm/fedora) folder=/var/cache/libdnf5 ;;
    rpm/suse) folder=/var/cache/zypp/packages ;;
    arch/*) folder=/var/cache/pacman/pkg ;;
  esac
  mkdir -p "$BASE/packages/$system" && printf '%s\n' -v "$BASE/packages/$system:$folder"
}

check_step() {               # check_step <step> <folder with 0.0.1 and new>: packaging/check.sh in the bare image, as root
  local options
  mapfile -t options < <(cache)
  step --pull=missing -v "$work/src:/src:ro" -v "$2:/packages/Пакеты для проверки:ro" "${options[@]}" \
    "$image" bash /src/packaging/check.sh "$recipe" "$1" "$PACKAGES"
}

package() {                  # package <system> <release>: build, check, put into the folder
  local system release image recipe container part moves words work build_image rc old file on failed=
  find_system "$1" "$2" || { say "no such system: $1 $2"; return 64; }
  say "=== $system $release"
  work=$BASE/work/$key-package-$system${release:+-$release}
  receive "$work" "$stage" || return
  [ -r "$work/src/packaging/$recipe/tools.sh" ] || { say "no recipe for $system"; return 64; }

  # Nothing of an earlier build may be taken for the result of this one.
  local record=$dist/.records/$folder/$system${release:+-$release}
  if read -r old file 2>/dev/null < "$record"; then rm -f "${dist:?}/$folder/${file:?}"; fi
  rm -rf "$record" "$work/out" "$work/build/packages"
  mkdir -p "$work/out" "$BASE/ccache-packages" "$dist/$folder" "$dist/.records/$folder"

  local containerfile=$work/src/packaging/containers/$container.Containerfile
  build_image=localhost/clip-build-$system${release:+-$release}:$( (cat "$containerfile"; echo "$image") | sha256sum | cut -c1-12)
  if [ -n "$refresh" ] && [ -z "$release" ]; then renew_image; else need_image "$build_image" "$containerfile" --build-arg "IMAGE=$image"; fi || return

  step --pull=never --network=none --userns=keep-id --tmpfs /tmp:mode=1777 -v "$work/src:/src:ro" -v "$work/build:/build" \
    -v "$work/out:/out" -v "$BASE/ccache-packages:/ccache" "$build_image" \
    bash "/src/$SCRIPT" --build-inside "$recipe" "$version" "$revision" "$system" "$release"; rc=$?
  case $rc in 0) ;; 1 | 2) say "the build for $system $release failed"; return 2 ;; *) return $rc ;; esac

  local built=$system
  for on in $system $([ "$system" != manjaro ] || echo arch); do
    # The same package on the second system.
    [ "$on" = "$system" ] || { find_system "$on" "" || return 64; say "--- the package of $built on $on"; }
    for file in install record update gnome; do
      check_step $file "$work/out"; rc=$?
      case $rc in 0) ;; 1) failed=1 ;; *) return $rc ;; esac
    done
    [ "$on" = "$built" ] || { [ -z "$failed" ] && echo "PASS: One package for Manjaro and Arch" || echo "FAIL: One package for Manjaro and Arch"; }
  done
  [ -z "$failed" ] || { say "a check for $built failed; its package is not in the folder"; return 1; }

  file=$(ls "$work/out/new")
  cp "$work/out/new/$file" "$dist/$folder/$([ "$built" = arch ] && echo "${file/-x86_64/-arch}" || echo "$file")" || return 70
  [ "$built" != arch ] || file=${file/-x86_64/-arch}
  echo "$state $file" > "$record"
  [[ $folder != *-test ]] || [ -n "$as" ] || echo "PASS: Uncommitted changes"
  say "$dist/$folder/$file"
}

renew_image() {              # systems without releases move on
  local before after
  before=$(unlocked podman image inspect --format '{{.Id}}' "$build_image" 2>/dev/null)
  [ -z "$before" ] || unlocked podman untag "$before" "$build_image" || return 70
  need_image "$build_image" "$containerfile" --no-cache --build-arg "IMAGE=$image"; after=$?
  if [ $after != 0 ]; then [ -z "$before" ] || unlocked podman tag "$before" "$build_image"; return $after; fi
  # By its number, because nothing else may be removed.
  [ -z "$before" ] || unlocked podman rmi "$before" >/dev/null
}

on_laptop() {                # on_laptop <checkout key> <uploaded tree> <state> <suffix> <as> <revision> <refresh> <action> <system:release...>
  local key=$1 state=$3 suffix=$4 as=$5 revision=$6 refresh=$7 action=$8; stage=$2; shift 8
  local cpus=2 place= when=first name=clip-run-$$ alone= version folder dist=$BASE/dist result=0 rc entry
  trap 'rm -rf "$stage"' EXIT
  caller=$(parent $$)
  version=${as:-$(project_version "$stage")}
  folder=clip-$version$suffix
  mkdir -p "$dist/.records"
  case $action in
    folder) make_folder; return ;;
    fits | played) still_fits; return ;;
    exec) run_command "$@"; return ;;
  esac
  for entry; do
    package "${entry%%:*}" "${entry#*:}"; rc=$?
    [ $rc = 0 ] || [ $result != 0 ] || result=$rc
    case $rc in 64 | 75 | 76) return $rc ;; esac
  done
  return $result
}

run_command() {              # run_command <system:release> <command...>
  local system release image recipe container part moves words work options
  find_system "${1%%:*}" "${1#*:}" || return 64
  shift
  work=$BASE/work/$key-package-exec
  receive "$work" "$stage" || return
  mapfile -t options < <(cache)
  in_place first --pull=missing -v "$work/src:/src:ro" "${options[@]}" "$image" "$@"
}

fill() {                     # fill <file> <NAME=value...>: the text with every @NAME@ replaced; a value may have several lines
  local text pair; text=$(cat "$1"); shift
  for pair; do text=${text//"@${pair%%=*}@"/"${pair#*=}"}; done
  if [[ $text =~ @[A-Z_]+@ ]]; then echo "not filled in: ${BASH_REMATCH[0]}" >&2; return 1; fi
  printf '%s\n' "$text"
}

supported_gnome() { sed -n 's/.*"shell-version": *\[\(.*\)\].*/\1/p' "$1" | tr -d '"'; }     # supported_gnome <metadata.json>: 48, 50, 51

make_folder() {              # everything that is handed over, from packages of this state that have passed their checks
  local target=$dist/$folder system release image recipe container part moves words made file language
  local missing= systems= expected=(README-en.txt README-ru.txt SHA256SUMS install.sh)
  while read -r system release image recipe container part moves words; do
    release=${release#-} made= file=
    read -r made file 2>/dev/null < "$dist/.records/$folder/$system${release:+-$release}"
    if [ "$made" = "$state" ] && [ -f "$target/$file" ]; then
      expected+=("$file")
      [ "$part" != folder ] || systems+="${systems:+$'\n'}  - ${words//@/$release}"
    elif [ "$part" = folder ]; then
      missing+=" $system${release:+:$release}"
    fi
  done < <(table)
  [ -z "$missing" ] || { say "no checked package from this state of the project for:$missing"; return 1; }
  local gnome; gnome=$(supported_gnome "$stage/gnome/extension/metadata.json.in") && [ -n "$gnome" ] || return 70

  for language in ru en; do
    fill "$stage/packaging/folder/README-$language.txt.in" "VERSION=$version" "SYSTEMS=$systems" "GNOME=$gnome" > "$target/README-$language.txt" || return 70
  done
  fill "$stage/packaging/folder/install.sh" "VERSION=$version" "GNOME=$gnome" > "$target/install.sh" && chmod 755 "$target/install.sh" || return 70
  (cd "$target" && sha256sum clip* > SHA256SUMS && sha256sum -c --strict --quiet SHA256SUMS) || return 70
  if [ "$(printf '%s\n' "${expected[@]}" | sort)" = "$(ls -A "$target" | sort)" ] &&
    [ "$(wc -l < "$target/SHA256SUMS")" = $((${#expected[@]} - 4)) ] &&
    [ "$(grep '^  - ' "$target/README-ru.txt")" = "$systems" ] && [ "$(grep '^  - ' "$target/README-en.txt")" = "$systems" ]; then
    echo "PASS: Folder is complete"
  else
    echo "FAIL: Folder is complete"; ls -A "$target"; return 1
  fi
  say "$target"; ls -l "$target"
}

still_fits() {               # the package of the newest folder on the systems whose Qt and GNOME can change
  local system release image recipe container part moves words from file work rc bad= gnome= broken= step entries entry noticed=
  # Only a folder that was put together; one for tests if there is no other.
  from=$(ls "$dist"/clip-*/SHA256SUMS 2>/dev/null | sed 's,/SHA256SUMS$,,' | sort -V)
  from=$(grep -v -- '-test$' <<< "$from" | grep . || cat <<< "$from")
  from=$(tail -n 1 <<< "$from")
  [ -n "$from" ] || { say "there is no folder yet: tools/package.sh --folder"; return 64; }
  say "packages of ${from##*/}"
  mapfile -t entries < <(table | awk '$7 == "moves" { print $1 ":" $2 }')
  [ "$action" != played ] || entries=(fedora:45)
  for entry in "${entries[@]}"; do
    release=${entry#*:}; find_system "${entry%%:*}" "${release#-}" || return 64
    case $system in
      fedora) file=$(ls "$from"/clip-*.fc"$release".x86_64.rpm 2>/dev/null) ;;
      tumbleweed) file=$(ls "$from"/clip-*.tw.x86_64.rpm 2>/dev/null) ;;
      arch) file=$(ls "$from"/clip-*-arch.pkg.tar.zst 2>/dev/null || ls "$from"/clip-*-x86_64.pkg.tar.zst 2>/dev/null) ;;
      *) file=$(ls "$from"/clip-*-x86_64.pkg.tar.zst 2>/dev/null) ;;
    esac
    [ -n "$file" ] || { say "$words: no package in ${from##*/}"; bad+=" $system"; continue; }
    work=$BASE/work/$key-package-$system${release:+-$release}
    receive "$work" "$stage" || return
    rm -rf "$work/fits"; mkdir -p "$work"/fits/new && cp "$file" "$work/fits/new/" || return 70
    [ "$action" != played ] || { mkdir "$work/fits/played" && cp "$from"/clip_*+debian13_amd64.deb "$work/fits/played/"; } || return 70
    check_step fits "$work/fits"; rc=$?
    case $rc in
      0) echo "${words}: fits" ;;
      1) echo "${words}: does not fit any more"; bad+=" $system" noticed=1 ;;
      *) return $rc ;;
    esac
    [ "$action" != played ] || continue
    # Where the package does not fit, it would not record beside GNOME either, for another reason.
    step=fits-gnome; [ $rc = 0 ] || step=names-gnome
    check_step $step "$work/fits"; rc=$?
    case $rc in 0) ;; 1) gnome+="${gnome:+, }$words" ;; 2) broken+="${broken:+, }$words" ;; *) return $rc ;; esac
  done
  if [ -n "$gnome" ]; then
    echo "On $gnome Clip's extension does not name the GNOME that is there now. A new build of the package does not help."
    echo "What to do: gnome/README.md"
  fi
  [ -z "$broken" ] || echo "On $broken the extension names the GNOME that is there, but nothing was recorded beside it: see above. This is a fault to repair."
  [ -n "$bad" ] || { [ -z "$gnome$broken" ]; return; }
  echo "What to do: build a new package for$bad and tell the users of these systems:"
  echo "  git checkout v${from##*/clip-}; tools/package.sh --refresh --revision <n+1>$bad"
  echo "More in the header of tools/package.sh."
  [ "$action" != played ] || { [ -n "$noticed" ] && echo "PASS: Package no longer fits"; }
  return 1
}

# ----- in the container that builds, as an ordinary user and without network

build_inside() {             # build_inside <recipe> <version> <revision> <system> <release>
  local recipe=$1 version=$2 revision=$3 system=$4 release=$5 now kind
  local jobs; jobs=$(nproc_allowed)
  export HOME=/build/home CCACHE_DIR=/ccache CCACHE_BASEDIR=/build/packages CCACHE_NOHASHDIR=1 CCACHE_MAXSIZE=5G
  export CMAKE_CXX_COMPILER_LAUNCHER=ccache CMAKE_C_COMPILER_LAUNCHER=ccache CMAKE_BUILD_PARALLEL_LEVEL=$jobs LC_ALL=C.UTF-8
  mkdir -p "$HOME"
  # 0.0.1 is the earlier version of the checks. It also has another licence, which must appear in its package. It is the same
  # code, so its tests are left out.
  for kind in 0.0.1 new; do
    [ $kind = new ] || local version=0.0.1 revision=1
    ( build_one ) || { echo "the package of version $version could not be built" >&2; return 2; }
    version=$2 revision=$3
  done
}

build_one() {
  local top=/build/packages/$kind source licence licence_text parts wayland file values now
  source=$top/clip-$version
  mkdir -p "$top" /out/$kind && cp -r /src "$source" && cd "$top" || return
  chmod -R u+w "$source"
  sed -i "s/^project(Clip VERSION [0-9.]*/project(Clip VERSION $version/" "$source/CMakeLists.txt"
  [ $kind = new ] || sed -i '1s/^MIT /ISC /; s/^SOFTWARE\.$/Licence that was changed for the check/' "$source/LICENSE"
  [ $kind = new ] || sed -i 's/\(SPDX-FileCopyrightText: \).*/\1Somebody else for the check/' "$source/app/protocols/keystate.xml"
  # LICENSE holds the text of the licence and nothing else, so that GitHub names the licence; its first line gives the
  # short name. NOTICE says for the repository which parts have other licences; the packages get the notice made below.
  licence=$(sed -n '1s/ License$//p' "$source/LICENSE")
  licence_text=$(cat "$source/LICENSE")
  [ -n "$licence" ] && [ -n "$licence_text" ] || return
  printf '%s\n' "$licence_text" > "$source/packaging/LICENSE"
  # KDE's descriptions of interfaces, from which a part of the programs is generated: the copyright lines as in the files.
  grep -L 'SPDX-License-Identifier: LGPL-2.1-or-later$' "$source"/app/protocols/*.xml | grep . && return 1
  parts=$(sed -n 's/^ *SPDX-FileCopyrightText: //p' "$source"/app/protocols/*.xml) && [ -n "$parts" ] || return
  # Those of wayland-protocols: copyright and licence stand in each file.
  wayland=$(sed -n '/<copyright>/,/<\/copyright>/{/copyright>/d; s/^    //; p}' "$source"/app/protocols/wayland/*.xml) && grep -q '^Copyright' <<< "$wayland" || return
  { echo "Clip's programs contain code generated from descriptions of Wayland interfaces of KDE."
    echo "These are under the GNU Lesser General Public License, version 2.1 or later (SPDX:"
    echo "LGPL-2.1-or-later), the text of which is in LGPL-2.1-or-later.txt beside this file. Copyright:"
    sed 's/^/  /' <<< "$parts"
    printf '\nThey also contain code generated from descriptions of wayland-protocols, under this licence:\n\n%s\n' "$wayland"
  } > "$source/packaging/NOTICE"
  values=("VERSION=$version" "REVISION=$revision" "LICENCE=$licence" "MAINTAINER=$MAINTAINER"
    "COPYRIGHT=$(sed -n 's/^Copyright (c) //p' <<< "$licence_text")"
    "PARTS_COPYRIGHT=$(sed '2,$s/^/           /' <<< "$parts")"
    "WAYLAND_COPYRIGHT=$(sed -n 's/^Copyright © //p' <<< "$wayland" | sed '2,$s/^/           /')"
    "WAYLAND_PARAGRAPH=$(sed 's/^$/./; s/^/ /' <<< "$wayland")"
    "LICENCE_PARAGRAPH=$(sed 's/^$/./; s/^/ /' <<< "$licence_text")")
  case $recipe in
    debian)
      mkdir -p "$source/debian/source"
      for file in control rules copyright; do
        fill "$(ls "$source/packaging/debian/$file"*)" "${values[@]}" > "$source/debian/$file" || return
      done
      cp "$source/packaging/debian/source/format" "$source/debian/source/"
      chmod +x "$source/debian/rules"
      printf 'clip (%s-%s+%s%s) unstable; urgency=medium\n\n  * Clip %s.\n\n -- %s  %s\n' \
        "$version" "$revision" "$system" "$release" "$version" "$MAINTAINER" "$(date -R)" > "$source/debian/changelog"
      cd "$source" && DEB_BUILD_OPTIONS="parallel=$jobs noautodbgsym$([ $kind = new ] || echo " nocheck")" dpkg-buildpackage -us -uc -b &&
        cp "$top"/clip_*.deb /out/$kind/ ;;
    rpm)
      # Fedora has its own mark for the release.
      local dist=()
      case $system in leap) dist=(--define "dist .leap$release") ;; tumbleweed) dist=(--define "dist .tw") ;; esac
      mkdir -p SOURCES
      tar -czf "SOURCES/clip-$version.tar.gz" "clip-$version" &&
        fill "$source/packaging/rpm/clip.spec.in" "${values[@]}" "DATE=$(LC_ALL=C date '+%a %b %d %Y')" > clip.spec &&
        RPM_BUILD_NCPUS=$jobs rpmbuild -bb $([ $kind = new ] || echo --nocheck) --define "_topdir $top" "${dist[@]}" clip.spec &&
        cp RPMS/x86_64/clip-*.rpm /out/$kind/ ;;
    arch)
      tar -czf "clip-$version.tar.gz" "clip-$version" &&
        fill "$source/packaging/arch/PKGBUILD.in" "${values[@]}" > PKGBUILD &&
        PACKAGER=$MAINTAINER makepkg $([ $kind = new ] || echo --nocheck) && cp clip-*-x86_64.pkg.tar.zst /out/$kind/ ;;
  esac && [ "$(ls /out/$kind | wc -l)" = 1 ]
}

case ${1-} in
  --on-laptop) shift; on_laptop "$@"; exit ;;
  --build-inside) shift; build_inside "$@"; exit ;;
esac

# ----- on the workstation

main() {                     # read to its end before it runs, so that an edit meanwhile does no harm
  local as= revision=1 refresh= action= systems=() entry name release other each part state suffix host key _
  while [ $# -gt 0 ]; do
    case $1 in
      --as) [[ ${2-} =~ ^[0-9]+(\.[0-9]+)+$ ]] || usage; as=$2; shift 2 ;;
      --revision) [[ ${2-} =~ ^[1-9][0-9]*$ ]] || usage; revision=$2; shift 2 ;;
      --refresh) refresh=1; shift ;;
      --folder) [ $# = 1 ] || usage; action=folder; shift ;;
      --still-fits) action=fits; [ "${2-}" != --played ] || { action=played; shift; }; [ $# = 1 ] || usage; shift ;;
      --exec) [ $# -ge 3 ] || usage; action=exec; shift; break ;;
      -*) usage ;;
      *) break ;;
    esac
  done
  [ -n "$action" ] || { [ $# -gt 0 ] || usage; action=build; }

  if [ $action = build ] && [ "$*" = all ]; then
    while read -r name release _ _ _ part _; do
      [ "$part" != folder ] || systems+=("$name:${release#-}")
    done < <(table)
  elif [ $action = build ] || [ $action = exec ]; then
    for entry; do
      name=${entry%%:*} release=
      [ "$name" = "$entry" ] || release=${entry#*:}
      [[ $entry =~ ^[a-z]+(:[A-Za-z0-9.]+)?$ ]] && find_system "$name" "$release" || { echo "No such system: $entry" >&2; exit 64; }
      if [ -n "${entry##*:*}" ] && [ -n "$release" ]; then   # no release named: each of the table
        while read -r other each _; do [ "$other" != "$name" ] || systems+=("$name:$each"); done < <(table)
      else
        systems+=("$name:$release")
      fi
      [ $action != exec ] || { shift; systems=("${systems[0]}" "$@"); break; }
    done
  fi

  find_laptop
  # What this is built from: the commit, and what differs from it.
  state=$(git rev-parse HEAD) suffix=
  if [ -n "$(git status --porcelain)" ]; then
    suffix=-test
    state+=-$( (git diff HEAD; git ls-files -oz --exclude-standard | xargs -0r cat) | sha256sum | cut -c1-12)
  elif [ "${*-}" = all ]; then
    refresh=1
  fi
  [ -z "$as" ] || suffix=-test
  send_checkout "$state" "$suffix" "$as" "$revision" "$refresh" "$action" "${systems[@]}"
}
main "$@"; exit
