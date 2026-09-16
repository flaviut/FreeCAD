set -e

# CLion and fc-build configure the Nix tree with the same preset and flags.
if [[ ${1-} != --build ]]; then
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
fi

exec @cmake@ "$@"
