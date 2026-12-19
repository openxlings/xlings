#!/usr/bin/env bash
set -euo pipefail

source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/project_test_lib.sh"

SCENARIO_DIR="$ROOT_DIR/tests/e2e/scenarios/project_home"
HOME_DIR="$(runtime_home_dir project_home_home)"
PROJECT_INDEX_DIR="$ROOT_DIR/tests/e2e/fixtures/project_index"
CONFIG_BACKUP="$(prepare_scenario "$SCENARIO_DIR" "$HOME_DIR")"
cleanup() {
  restore_scenario "$SCENARIO_DIR" "$HOME_DIR" "$CONFIG_BACKUP"
}
trap cleanup EXIT
write_home_config "$HOME_DIR" "GLOBAL" "$PROJECT_INDEX_DIR"

(cd "$SCENARIO_DIR" && run_xlings "$HOME_DIR" "$SCENARIO_DIR" config) || true

(cd "$SCENARIO_DIR" && run_xlings "$HOME_DIR" "$SCENARIO_DIR" update)

(cd "$SCENARIO_DIR" && run_xlings "$HOME_DIR" "$SCENARIO_DIR" -y install)

PROJECT_STATE="$SCENARIO_DIR/.xlings/.xlings.json"
[[ -f "$PROJECT_STATE" ]] || fail "project home runtime state file missing"
grep -q '"workspace"' "$PROJECT_STATE" \
  || fail "project home runtime state missing workspace"
grep -q '"versions"' "$PROJECT_STATE" \
  || fail "project home runtime state missing versions"
grep -q '22.17.1' "$PROJECT_STATE" \
  || fail "project home runtime state missing installed node version"
if grep -q '"index_repos"' "$PROJECT_STATE"; then
  fail "project home runtime state should not duplicate declarative index_repos"
fi

cmp -s "$CONFIG_BACKUP" "$SCENARIO_DIR/.xlings.json" \
  || fail "project manifest .xlings.json should remain unchanged"
if grep -q '"versions"' "$SCENARIO_DIR/.xlings.json"; then
  fail "project manifest .xlings.json should remain declarative and not gain versions"
fi

[[ -x "$SCENARIO_DIR/.xlings/subos/_/bin/node" ]] \
  || fail "project home anonymous subos node shim missing"
NODE_VER="$({
  cd "$SCENARIO_DIR"
  env XLINGS_HOME="$HOME_DIR" "$SCENARIO_DIR/.xlings/subos/_/bin/node" --version
})"
[[ "$NODE_VER" == "v22.17.1" ]] || fail "project home node shim did not resolve expected version"

# A project's state that cannot be read is derived data: the next install moves it aside, says so
# once (scope.state_rebuilt), and registers the package again from the store. Before 2026.12.19.1
# every install into the project failed with "cannot observe metadata" and named no file.
printf '{ not json' > "$PROJECT_STATE"
REBUILT="$(cd "$SCENARIO_DIR" && run_xlings "$HOME_DIR" "$SCENARIO_DIR" -y install 2>&1)" \
  || fail "an install over an unreadable project state failed: $REBUILT"
assert_contains "$REBUILT" ".xlings.json.unreadable" "the rebuild names where the unreadable state was kept"
[[ -f "$PROJECT_STATE.unreadable" ]] || fail "the unreadable state was not kept beside itself"
grep -q '22.17.1' "$PROJECT_STATE" || fail "the rebuilt state does not register node again"
NODE_VER="$({
  cd "$SCENARIO_DIR"
  env XLINGS_HOME="$HOME_DIR" "$SCENARIO_DIR/.xlings/subos/_/bin/node" --version
})"
[[ "$NODE_VER" == "v22.17.1" ]] || fail "node did not resolve after the state was rebuilt"

log "PASS: project_home scenario"
