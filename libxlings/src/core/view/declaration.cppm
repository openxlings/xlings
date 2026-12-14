export module xlings.core.view.declaration;

// A scope's declaration (design 2026-12-15, the specification docs/specs/xlings-toml.md): the file a person
// writes (`:core`), the SubOSes of a project beside one another (`:compose`), the writer of `[dependencies]`
// (`:edit`, D118) and `xlings.lock` (`:lock`, D117).
export import :core;
export import :compose;
export import :edit;
export import :lock;
