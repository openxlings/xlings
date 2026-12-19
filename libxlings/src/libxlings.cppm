// libxlings: xlings as a library. The package manager's operations over a home, as values and
// events; no command line, no terminal, no process exit. This module is the whole public
// surface at one `api_level`; a program may import the parts it uses instead.
//
// The explanation is docs/specs/libxlings.md and the interface inventory is
// docs/generated/libxlings-interface.md.
export module libxlings;

export import libxlings.version;
export import libxlings.events;
export import libxlings.package;
export import libxlings.home;
export import libxlings.layout;
export import libxlings.index;
export import libxlings.resolve;
export import libxlings.install;
export import libxlings.versions;
export import libxlings.installed;
export import libxlings.remove;
export import libxlings.network;
export import libxlings.worker;
export import libxlings.store;
export import libxlings.environment;
