#!/usr/bin/env bash
set -euo pipefail

P4_NAME=${P4_NAME:-rps_4path_tna}
SDE=${SDE:-/root/SDE/9.0.0/bf-sde-9.0.0}
SDE_INSTALL=${SDE_INSTALL:-$SDE/install}
SRC=${SRC:-/root/fap_dpdk_switch/rps_4path_tna.p4}
WORKDIR=${WORKDIR:-$SDE/pkgsrc/p4-examples/p4_16_programs/$P4_NAME}

mkdir -p "$WORKDIR"
cp "$SRC" "$WORKDIR/$P4_NAME.p4"
cd "$WORKDIR"

"$SDE/pkgsrc/p4-build/configure" \
    --with-tofino \
    --with-p4c=p4c \
    --prefix="$SDE_INSTALL" \
    --bindir="$SDE_INSTALL/bin" \
    P4_NAME="$P4_NAME" \
    P4_PATH="$WORKDIR/$P4_NAME.p4" \
    P4_VERSION=p4-16 \
    P4_ARCHITECTURE=tna \
    LDFLAGS="-L$SDE_INSTALL/lib" \
    --enable-thrift

make -j"$(nproc)"
make install
