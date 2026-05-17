#! /usr/bin/env bash
set -e

OUT_FILE="git_version.h"

HASH=$(git rev-parse --verify HEAD)
SHORT8=${HASH:0:8}

DIRTY=0
if ! git diff --quiet || ! git diff --cached --quiet; then
    DIRTY=1
fi

if [ "$DIRTY" -eq 1 ]; then
    EFFECTIVE="0UL"
else
    EFFECTIVE="0x${SHORT8}UL"
fi

cat > "$OUT_FILE" <<EOF
#pragma once
#include <stdint.h>

static const uint32_t GIT_COMMIT_ID = 0x${SHORT8}UL;
static const uint8_t GIT_DIRTY = ${DIRTY};
static const uint32_t GIT_COMMIT_ID_EFFECTIVE = ${EFFECTIVE};
EOF
