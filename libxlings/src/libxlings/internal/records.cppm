// The facts an operation reports (the machine interface's data records, interface-ndjson-v1 §6.3,
// §7) as the values the public modules return. Pure: JSON text in, a value out; a record that is
// absent or does not have the shape reads as an empty value, never as a failure -- whether the
// operation failed is its exit, decided before these are read.
export module xlings.libapi.records;

import std;
import libxlings.home;
import libxlings.package;
import libxlings.index;
import libxlings.resolve;
import libxlings.install;
import libxlings.versions;
import libxlings.installed;
import xlings.libapi;

export namespace xlings::libapi::records {

// `scope_change`: the scope after a write.
libxlings::Change change(const Outcome& outcome);

// `packages` (search results), `package_info`, `index_synced` of an update, `index_synced` of a staging.
std::vector<libxlings::index::Package> packages(std::string_view json);
std::optional<libxlings::index::Package> package(std::string_view json);
libxlings::index::SyncReport sync_report(std::string_view json);
std::filesystem::path staged_dir(std::string_view json);

// `payload_status`, in the order of the references asked.
std::vector<libxlings::resolve::Payload> payloads(std::string_view json, std::span<const libxlings::PackageRef> asked);

// `install_plan`: the steps; an absent record is no step.
std::vector<libxlings::install::Step> install_steps(std::string_view json);

// `installed_versions`, `installed_packages`.
libxlings::versions::List version_list(std::string_view json, std::string_view program);
libxlings::installed::Listing installed_listing(std::string_view json);

}  // namespace xlings::libapi::records
