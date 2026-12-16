#!/usr/bin/env bash
# The build under test is this user's xlings.
source "$(dirname "$0")/../lib.sh"
step "xlings runs" ok -- X --version
# The index as published, not the snapshot the release carried: what the
# scenarios after this one test (a release predates what is added later).
step "the index is the published one" ok -- X update
step "an index answers" ok -- X search luban
done_
