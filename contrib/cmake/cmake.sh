set -e

# CLion and fc-build configure the Nix tree with the same preset and flags.
if [[ ${1-} != --build || $# -lt 2 || $2 == -* ]]; then
  preset=
  source_dir=$PWD
  build_dir=
  pending=
  for arg in "$@"; do
    case "$pending:$arg" in
      --preset:*) preset=$arg ;;
      -S:*) source_dir=$arg ;;
      -B:*) build_dir=$arg ;;
      :--preset|:-S|:-B) pending=$arg; continue ;;
      :--preset=*) preset=${arg#*=} ;;
      :-S?*) source_dir=${arg#-S} ;;
      :-B?*) build_dir=${arg#-B} ;;
    esac
    pending=
  done

  if [[ $preset == rel-with-deb-info ]]; then
    build_dir=${build_dir:-${FREECAD_BUILD_DIR:-$source_dir/@buildDir@}}
    launcher_flags=()
    if [[ -n ${CMAKE_C_COMPILER_LAUNCHER:-} || -n ${CMAKE_CXX_COMPILER_LAUNCHER:-} ]]; then
      launcher_flags=(
        -DFREECAD_USE_CCACHE=OFF
        "-DCMAKE_C_COMPILER_LAUNCHER=${CMAKE_C_COMPILER_LAUNCHER:-}"
        "-DCMAKE_CXX_COMPILER_LAUNCHER=${CMAKE_CXX_COMPILER_LAUNCHER:-}"
      )
    fi
    exec @cmake@ -B "$build_dir" -G "${CMAKE_GENERATOR:-Ninja}" @configureFlags@ "${launcher_flags[@]}" "$@"
  fi

  exec @cmake@ "$@"
fi

build_dir=$2
shift 2

cmake_args=()
native_args=()
jobs=${FREECAD_BUILD_JOBS:-@jobs@}
explicit_jobs=0
verbose=0
while (( $# )); do
  case "$1" in
    --)
      shift
      native_args=("$@")
      break
      ;;
    -j|--parallel)
      explicit_jobs=1
      jobs=""
      if [[ ${2-} =~ ^[0-9]+$ ]]; then
        jobs=$2
      fi
      ;;
    -j[0-9]*|--parallel=*)
      explicit_jobs=1
      jobs=${1#-j}
      jobs=${jobs#--parallel=}
      ;;
    -v|--verbose) verbose=1 ;;
  esac
  cmake_args+=("$1")
  shift
done
if (( ! explicit_jobs )) && [[ -n $jobs ]]; then
  cmake_args+=(--parallel "$jobs")
fi
export FREECAD_BUILD_JOBS=$jobs

if [[ -f "$build_dir/build.ninja" ]]; then
  # Ninja 1.13.2 needs explicit recompaction to recover corrupt dependency logs.
  @ninja@ -C "$build_dir" -t recompact
  quiet=1
  for arg in "${native_args[@]}"; do
    case "$arg" in
      -v|--verbose|--quiet) quiet=0 ;;
    esac
  done
  if (( quiet && ! verbose )); then
    native_args+=(--quiet)
  fi
fi

command=(@cmake@ --build "$build_dir" "${cmake_args[@]}")
if (( ${#native_args[@]} )); then
  command+=(-- "${native_args[@]}")
fi

exec @python@ @recorder@ --build-dir "$build_dir" -- "${command[@]}"
