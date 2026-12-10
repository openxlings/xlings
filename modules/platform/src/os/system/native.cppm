// What this build is for, where that is one system (linux, macos, windows): its conventions are
// constants. The manifest selects this unit for those targets; an image (`<arch>-openkal`) runs on
// every system a loader runs upon and takes system/openkal.cppm, where these are not constants.
export module xlings.platform:system;

import std;
import mcpplibs.os;

namespace xlings::platform_impl {

    // The separator of a list of directories (PATH): ':' or ';'.
    export inline constexpr char PATH_SEPARATOR = mcpplibs::os::path_list_separator;

    // The system's name in the package index's vocabulary ("linux", "macosx", "windows").
    export inline constexpr std::string_view OS_NAME =
        mcpplibs::os::is_windows ? std::string_view{"windows"}
      : mcpplibs::os::is_macos   ? std::string_view{"macosx"}
                                 : std::string_view{"linux"};

}  // namespace xlings::platform_impl
