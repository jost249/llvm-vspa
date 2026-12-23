#!/bin/sh
# Set up an LLVM/Clang tree with the VSPA2 backend and build clang + llc.
#   scripts/setup.sh [WORKDIR]     (default: the directory above this repo)
# WORKDIR/llvm-project: LLVM 23.1.8 + patches/llvm-23.1.8-vspa.patch, with the
# backend sources symlinked from this repo; WORKDIR/llvm-build: the build.
# Environment: JOBS (ninja -j, default 24), NICE (default 10).
set -e
REPO=$(cd "$(dirname "$0")/.." && pwd)
WORK=${1:-$(dirname "$REPO")}
TAG=llvmorg-23.1.8
SRC=$WORK/llvm-project
BUILD=$WORK/llvm-build
JOBS=${JOBS:-24}
NICE=${NICE:-10}

if [ ! -d "$SRC" ]; then
    git clone --depth 1 --branch $TAG https://github.com/llvm/llvm-project.git "$SRC"
fi
cd "$SRC"
if git diff --quiet; then
    git apply "$REPO/patches/llvm-23.1.8-vspa.patch"
fi
ln -sfn "$REPO/llvm/lib/Target/VSPA" llvm/lib/Target/VSPA
ln -sf "$REPO/clang/lib/Basic/Targets/VSPA.h" clang/lib/Basic/Targets/VSPA.h
ln -sf "$REPO/clang/lib/Basic/Targets/VSPA.cpp" clang/lib/Basic/Targets/VSPA.cpp
ln -sf "$REPO/clang/lib/CodeGen/Targets/VSPA.cpp" clang/lib/CodeGen/Targets/VSPA.cpp
ln -sf "$REPO/llvm/include/llvm/IR/IntrinsicsVSPA.td" llvm/include/llvm/IR/IntrinsicsVSPA.td
ln -sf "$REPO/clang/include/clang/Basic/BuiltinsVSPA.td" clang/include/clang/Basic/BuiltinsVSPA.td

mkdir -p "$BUILD"
cd "$BUILD"
if [ ! -f build.ninja ]; then
    cmake -G Ninja "$SRC/llvm" \
        -DCMAKE_BUILD_TYPE=Release -DLLVM_ENABLE_ASSERTIONS=ON \
        -DLLVM_TARGETS_TO_BUILD= -DLLVM_EXPERIMENTAL_TARGETS_TO_BUILD=VSPA \
        -DLLVM_DEFAULT_TARGET_TRIPLE=vspa2 \
        -DLLVM_ENABLE_PROJECTS=clang -DLLVM_PARALLEL_LINK_JOBS=4 \
        -DLLVM_OPTIMIZED_TABLEGEN=ON -DLLVM_INCLUDE_BENCHMARKS=OFF \
        -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_TESTS=OFF \
        -DCLANG_INCLUDE_TESTS=OFF -DLLVM_ENABLE_ZSTD=OFF \
        -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_ZLIB=OFF
fi
nice -n "$NICE" ninja -j "$JOBS" clang llc
echo "built: $BUILD/bin/clang, $BUILD/bin/llc"
