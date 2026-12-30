#!/usr/bin/env bash
# What the root's mcpp.toml states in [xlings] is the root's alone. Without a [workspace.xlings] beside it the table
# reaches every member by its position, libxlings among them: mcpp has deprecated that reading, and a program that
# builds on libxlings with --strict is refused (mcpp-community/mcpp#1181). [workspace.xlings] is where a table for the
# members goes, and it may be empty.
set -euo pipefail
cd "$(dirname "$0")/.."

if grep -qE '^\[(target\.[^]]+\.)?xlings(\.[a-z]+)?\]' mcpp.toml && ! grep -qE '^\[workspace\.xlings(\.[a-z]+)?\]' mcpp.toml; then
    echo "mcpp.toml: [xlings] stands without [workspace.xlings], so it reaches the members by its position" >&2
    exit 1
fi
echo "workspace tables lint: PASS"
