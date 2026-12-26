#!/bin/sh
# gen.sh [group ...] : make vec/<group>.vec with build/gen, three at a time (SEED=n for another set of the random parts)
cd "$(dirname "$0")"; mkdir -p vec
[ $# = 0 ] && set -- $(build/gen)
printf '%s\n' "$@" | xargs -P 3 -I{} build/gen {} vec/{}.vec $SEED
