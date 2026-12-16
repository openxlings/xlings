module xlings.core.confirm;

import std;
import luban.guard;
import xlings.runtime;

namespace xlings::confirm {

luban::guard::Reply StreamAsker::ask(const luban::guard::Question& q) {
    PromptEvent req;
    req.id = q.id;
    req.question = q.question;
    req.options = q.options;
    req.defaultValue = q.defaultValue;
    req.kind = PromptEvent::Kind::Confirm;
    return std::visit(EventStream::on{
        [](EventStream::Chosen&& c) -> luban::guard::Reply {
            return { .kind = luban::guard::Reply::Kind::Chosen, .value = std::move(c.value) };
        },
        [](EventStream::Cancelled&&) -> luban::guard::Reply {
            return { .kind = luban::guard::Reply::Kind::Cancelled };
        },
        [](EventStream::NobodyToAsk&&) -> luban::guard::Reply {
            return { .kind = luban::guard::Reply::Kind::NobodyToAsk };
        },
    }, stream_.prompt(std::move(req)));
}

Asked ask(EventStream& stream, std::string id, std::string question,
          bool autoYes, std::string_view yesSpelling) {
    StreamAsker asker(stream);
    return luban::guard::ask(asker, luban::guard::Question{ .id = std::move(id),
                                              .question = std::move(question) },
                      autoYes, yesSpelling);
}

}  // namespace xlings::confirm
