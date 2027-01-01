#!/bin/sh
# vagent-stages.sh OUT FILE...: writes the sources of the VAgent compiler's
# stages to OUT as initializers {"checker", R"vagent(...)vagent"sv}, for
# apps/common/xanadu/vagent/inlang_stage.cpp to include.
set -eu
out=$1
shift
{
  for stage in "$@"; do
    printf '{"%s", R"vagent(' "$(basename "$stage" .vagent)"
    cat "$stage"
    printf ')vagent"sv},\n'
  done
} >"$out"
