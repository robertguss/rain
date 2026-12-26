#!/bin/sh
set -eu

if [ "${GITHUB_EVENT_NAME:-}" = pull_request ] &&
    [ -n "${BASE_SHA:-}" ] && [ -n "${HEAD_SHA:-}" ] &&
    parents=$(git rev-list --parents -n 1 HEAD) &&
    [ "${parents#* }" = "$BASE_SHA $HEAD_SHA" ] &&
    changes=$(git diff --name-status --no-renames "$BASE_SHA" HEAD --) &&
    [ "$changes" = "$(printf 'M\tREADME.md')" ]; then
    echo "readme_only=true"
else
    echo "readme_only=false"
fi
