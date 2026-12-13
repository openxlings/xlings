// xlings-door: answers an xlings image over the channel at its input until the image closes it --
// the host's provider (who the program runs as, owners, administrator rights, ending a program,
// devices), the SubOS environment's verbs (the external programs' table: the host's part, a file's
// owner; the image tells another home's dispatcher itself) and a hook worker's start.
import std;
import mcpplibs.os;
import luban.hostdoor;
import luban.hostdoor.host;
import luban.subos.door;
import luban.subos.door.worker;
import luban.subos.ports;

int main(int argc, char* argv[]) {
    if (argc != 1) {
        std::println(std::cerr, "{}: started by an xlings image, with a channel at its input; it takes no arguments",
                     argc > 0 ? argv[0] : "xlings-door");
        return 2;
    }
    auto channel = mcpplibs::os::channel::endpoint::from_input();
    if (!channel) {
        std::println(std::cerr, "xlings-door: no channel at its input: {}", channel.error().message());
        return 2;
    }
    auto provider = luban::hostdoor::host::provider();
    luban::subos::door::add_environment_verbs(provider, luban::subos::Ports{});
    luban::subos::door::worker::add_door_verbs(provider);
    provider.serve(*channel);
    return 0;
}
