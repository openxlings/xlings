export module xlings.core.diag.codes;

import std;
import luban.diag;

// xlings' code table (design 2026-12-11 §6.4.1): every code a diagnostic of xlings carries, what
// it means and its ways out, one row each. `emit` checks each diagnostic against its row; the
// reference (`docs/generated/diagnostic-codes.md`) is generated from it; the scenario named by
// `proof` raises the code and runs every way of its row (tests/e2e/test_diag_actions.cpp).
// A new code is a new row here, with its scenario.
export namespace xlings::diag::codes {

using luban::diag::Level;
using luban::diag::Reach;
using luban::diag::Row;

// The rows, ordered by code.
std::span<const Row> table();

// The row of `code`, or none.
const Row* find(std::string_view code);

}  // namespace xlings::diag::codes
