#!/usr/bin/env bash
# Compile one file for armv7 with the original game's flags (docs/toolchain.md#compile-flags), with the original's
# compiler: the Windows NDK r15c clang.exe, under wine (docs/toolchain.md#the-windows-host).
#
#   tools/cc.sh [--arch armv7|arm64] [--lib] [--c|--c++|--ir] <source> <output.o> [extra flags...]
#
# --arch  the target: armv7 (the default, lib/armeabi-v7a) or arm64 (lib/arm64-v8a; docs/toolchain.md#arm64-flags).
#         GTASA_ARCH=arm64 does the same
# --lib   third-party library flags (no -ffinite-math-only)
# --c     compile as C (default: by extension, .c is C, everything else C++)
# --c++   compile as C++ (libjpeg's .C files were compiled as C++)
# --ir    compile LLVM IR (a .ll from -S -emit-llvm) with the same target and code generation flags; add
#         -Xclang -disable-llvm-passes for code generation only (docs/decompiling.md#5-working-from-the-ir). For
#         arm64 it runs LLVM's opt and llc, built from the compiler's own sources by tools/build-debug-clang.sh,
#         which take -ffp-contract=fast for IR where clang can't (below)
#
# GTASA_CLANG=linux compiles with the Linux NDK's ndk-clang/ndk-clang++ instead: about twice as fast, no wine, and the
# same code except where the host's unstable sorts decide it (a few functions; docs/toolchain.md#the-windows-host).
set -euo pipefail

lib=0 lang= arch=${GTASA_ARCH:-armv7}
while [[ $# -gt 0 && $1 == --* ]]; do
  case $1 in
    --arch) arch=$2; shift ;;
    --lib) lib=1 ;;
    --c) lang=c ;;
    --c++) lang=c++ ;;
    --ir) lang=ir ;;
    *) echo "unknown option $1" >&2; exit 2 ;;
  esac
  shift
done
src=$1 out=$2; shift 2
[[ -z $lang ]] && { [[ $src == *.c ]] && lang=c || lang=c++; }

case $arch in
  armv7)
    flags=(
      -target armv7-none-linux-androideabi
      -gcc-toolchain "$ANDROID_NDK_HOME/toolchains/arm-linux-androideabi-4.9/prebuilt/linux-x86_64"
      --sysroot="$ANDROID_NDK_HOME/sysroot"
      -isystem "$ANDROID_NDK_HOME/sysroot/usr/include/arm-linux-androideabi"
      -D__ANDROID_API__=24
      -march=armv7-a -mthumb -mfpu=neon -mfloat-abi=softfp
      -O2 -g -fpic -fno-strict-aliasing -fstack-protector -funwind-tables -fno-math-errno
    ) ;;
  arm64)
    # docs/toolchain.md#arm64-flags: armv7's flags but for the target, plus -ffp-contract=fast (fused fmadd/fmsub)
    flags=(
      -target aarch64-none-linux-android
      -gcc-toolchain "$ANDROID_NDK_HOME/toolchains/aarch64-linux-android-4.9/prebuilt/linux-x86_64"
      --sysroot="$ANDROID_NDK_HOME/sysroot"
      -isystem "$ANDROID_NDK_HOME/sysroot/usr/include/aarch64-linux-android"
      -D__ANDROID_API__=24
      -O2 -g -fpic -fno-strict-aliasing -fstack-protector -funwind-tables -fno-math-errno -ffp-contract=fast
    ) ;;
  *) echo "tools/cc.sh: --arch is armv7 or arm64" >&2; exit 2 ;;
esac
if [[ $lang == c++ ]]; then
  compiler=ndk-clang++
  # libc++ (docs/toolchain.md), as ndk-build adds it for APP_STL := c++_static: its <math.h> has the float overloads
  # the game calls (acos(float) inlines to acosf)
  flags+=(-x c++ -std=gnu++14 -fno-exceptions -fno-rtti
    -isystem "$ANDROID_NDK_HOME/sources/cxx-stl/llvm-libc++/include"
    -isystem "$ANDROID_NDK_HOME/sources/android/support/include"
    -isystem "$ANDROID_NDK_HOME/sources/cxx-stl/llvm-libc++abi/include")
elif [[ $lang == ir ]]; then
  compiler=ndk-clang
  flags+=(-x ir -Wno-unused-command-line-argument)
else
  compiler=ndk-clang
fi
[[ $lib == 0 ]] && flags+=(-ffinite-math-only)

# A separate build directory is used for this profile. The matching/original profile never sets
# this variable, so its compiler inputs and expected binary remain unchanged.
case ${GTASA_BUILD_PROFILE:-original} in
  original) ;;
  standalone)
    [[ $lib == 1 ]] || flags+=(-DINDOROLEPLAY_STANDALONE=1)
    ;;
  *) echo "tools/cc.sh: GTASA_BUILD_PROFILE must be original or standalone" >&2; exit 2 ;;
esac

mkdir -p "$(dirname "$out")"
repo=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)

# arm64 IR: clang doesn't parse language options for -x ir (clang/lib/Frontend/CompilerInvocation.cpp: no
# ParseLangArgs for IK_LLVM_IR), so -ffp-contract=fast's LangOptions::FPC_Fast never becomes the TargetMachine's
# AllowFPOpFusion = FPOpFusion::Fast (clang/lib/CodeGen/BackendUtil.cpp, initTargetOptions): IR compiles get Strict.
# AArch64 reads it in the machine combiner (fmul + fadd into fmadd/fmsub), DAGCombiner's fusions and, in the -O2
# pipeline, SimplifyCFG's hoisting (AArch64TargetLowering::isProfitableToHoist). LLVM's opt and llc set it from
# -fp-contract=fast, so they run the IR here: opt for the -O2 pipeline (unless -Xclang -disable-llvm-passes), llc for
# code generation, with the target settings clang passes (`-###`). Both read bitcode (the IR is converted first, use
# lists kept) so that their LLVMContext can discard value names as clang's does for a source file
# (-discard-value-names: names that passes give new values change the -O2 result), and opt doesn't unique debug info
# types by ODR name (clang doesn't). This gives the source build's object on every unit tried, and from the
# frontend's IR its -O2 IR too (docs/decompiling.md#5-working-from-the-ir). GTASA_IR_CLANG=1 compiles with
# clang -x ir as before (no fusion)
if [[ $arch == arm64 && $lang == ir && ${GTASA_IR_CLANG:-0} != 1 ]]; then
  bld=${GTASA_LLVM_BUILD:-$repo/build/clang-r15c-build}
  for t in opt llc; do
    [[ -x $bld/bin/$t ]] || { echo "tools/cc.sh: arm64 IR needs $bld/bin/$t: run tools/build-debug-clang.sh" \
      "(GTASA_IR_CLANG=1 uses clang -x ir, which drops -ffp-contract=fast)" >&2; exit 2; }
  done
  # the original's host sorts, as tools/cc-debug.sh does (GTASA_CLANG=linux: glibc's, for ndk-clang's code)
  case ${GTASA_CLANG:-windows} in
    windows)
      [[ -f $bld/msqsort.so ]] || { echo "tools/cc.sh: no $bld/msqsort.so: run tools/build-debug-clang.sh" >&2; exit 2; }
      export LD_PRELOAD=$bld/msqsort.so${LD_PRELOAD:+:$LD_PRELOAD} ;;
    linux) ;;
    *) echo "tools/cc.sh: GTASA_CLANG is windows (the default) or linux" >&2; exit 2 ;;
  esac
  passes=1 s=0 ll=0 mllvm=()
  while [[ $# -gt 0 ]]; do
    case $1 in
      -Xclang)
        [[ ${2:-} == -disable-llvm-passes ]] || { echo "tools/cc.sh: arm64 IR: -Xclang ${2:-} isn't supported" >&2; exit 2; }
        passes=0; shift ;;
      -mllvm) mllvm+=("$2"); shift ;;   # to opt and llc both, as clang's reach its whole pipeline
      -S) s=1 ;;
      -emit-llvm) ll=1 ;;
      -c|-O2|-g|-w|-Wno-unused-command-line-argument) ;;
      *) echo "tools/cc.sh: arm64 IR (opt and llc) takes only -Xclang -disable-llvm-passes, -mllvm, -S and" \
           "-emit-llvm, not $1 (GTASA_IR_CLANG=1 runs clang -x ir)" >&2; exit 2 ;;
    esac
    shift
  done
  # clang's target settings (-target-cpu generic, -target-feature +neon, -mrelocation-model pic, -femulated-tls,
  # -backend-option -aarch64-fix-cortex-a53-835769=1; -disable-llvm-verifier); the rest is in the IR's function
  # attributes and module flags
  target=(-mtriple=aarch64-none-linux-android -relocation-model=pic -fp-contract=fast -emulated-tls -disable-verify)
  tmp=$(mktemp -d "${TMPDIR:-/tmp}/cc.XXXXXX")
  trap 'rm -rf "$tmp"' EXIT
  "$bld/bin/opt" -disable-debug-info-type-map "$src" -o "$tmp/in.bc"
  ir=$tmp/in.bc
  if [[ $passes == 1 ]]; then
    "$bld/bin/opt" -O2 "${target[@]}" -discard-value-names -disable-debug-info-type-map ${mllvm[@]+"${mllvm[@]}"} \
      "$ir" -o "$tmp/opt.bc"
    ir=$tmp/opt.bc
  fi
  if [[ $ll == 1 ]]; then   # the IR (after the -O2 pipeline unless disabled): text with -S, use lists kept
    if [[ $s == 1 ]]; then
      "$bld/bin/opt" -discard-value-names -disable-debug-info-type-map -S -preserve-ll-uselistorder "$ir" -o "$out"
    else
      cp "$ir" "$out"
    fi
  else
    [[ $s == 1 ]] && filetype=asm || filetype=obj
    "$bld/bin/llc" -O2 -filetype=$filetype "${target[@]}" -mcpu=generic -mattr=+neon -thread-model=posix \
      -aarch64-fix-cortex-a53-835769=1 -discard-value-names ${mllvm[@]+"${mllvm[@]}"} "$ir" -o "$out"
  fi
  exit 0
fi

case ${GTASA_CLANG:-windows} in
  linux) exec "$compiler" "${flags[@]}" -c "$src" -o "$out" "$@" ;;
  windows) ;;
  *) echo "tools/cc.sh: GTASA_CLANG is windows (the default) or linux" >&2; exit 2 ;;
esac

# The Windows build of the same clang: the Linux one gives the same code but where LLVM's result depends on the order
# in which the host's unstable sorts leave equal elements (msvcrt's qsort, libstdc++'s std::sort). Committed under
# thirdparty/ndk-r15c-windows (docs/third-party.md#vendored-copies) with its DLL and builtin headers, in the NDK's
# layout, so it finds them itself (as its -resource-dir); the rest of the NDK (sysroot, libc++) is the Linux one's, the
# same files, through wine's Z: drive. clang.exe compiles C++ too: the language comes from -x.
clang=$repo/thirdparty/ndk-r15c-windows/llvm/bin/clang.exe
[[ -f $clang ]] || { echo "tools/cc.sh: no $clang: it's committed; is the checkout complete?" >&2; exit 2; }
command -v wine >/dev/null || { echo "tools/cc.sh: wine isn't on PATH: run it in the devenv shell" >&2; exit 2; }

# The build's own wine prefix, made by the first compile (quietly: no Mono or Gecko, no window), the others wait
export WINEPREFIX=$repo/build/wine WINEDEBUG=-all WINEDLLOVERRIDES='mscoree,mshtml=' DISPLAY=
if [[ ! -f $WINEPREFIX/.ready ]]; then
  flock "$repo/build/wine.lock" bash -c '[[ -f $WINEPREFIX/.ready ]] || { rm -rf "$WINEPREFIX" &&
    wineboot -i >/dev/null 2>&1 && wineserver -w && touch "$WINEPREFIX/.ready"; }'
fi

# clang.exe can't write a file whose path (plus its temporary file's suffix) is longer than Windows' MAX_PATH, 260
# characters ("unable to open output file ...: 'Invalid argument'"): the object and the dependency file go to a short
# temporary directory first. Paths in the dependency file are made Unix paths, should clang.exe write any Windows ones
tmp=$(mktemp -d "${TMPDIR:-/tmp}/cc.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
args=() depfile=
while [[ $# -gt 0 ]]; do
  case $1 in
    -MF) depfile=$2; args+=(-MF "$tmp/d"); shift ;;
    *) args+=("$1") ;;
  esac
  shift
done
wine "$clang" "${flags[@]}" -c "$src" -o "$tmp/o" "${args[@]}"
if [[ -n $depfile ]]; then
  sed -E 's#(^|[[:space:]])[A-Za-z]:\\#\1/#g; s#\\([^[:space:]])#/\1#g' "$tmp/d" > "$depfile"
fi
mv "$tmp/o" "$out"
