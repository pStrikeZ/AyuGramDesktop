#!/bin/bash
set -e

cd Telegram
eval "$(python3 build/build_target.py linux-environment "$@")"
./configure.sh "$@"
# KEEP_GOING=1 lets ninja report every failing translation unit in one
# run instead of stopping at the first; the exit status still fails.
cmake --build "../out/$BUILD_KEY" --config "${CONFIG:-Release}" ${KEEP_GOING:+-- -k 0}
