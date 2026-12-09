// The mods' events (formats/db/mod_events.h) on Gran Turismo mode's league pages. A league page lists the script module
// EventData's arrays: [the page's name, EventInfo(race code), ...] (BeginnerHallEvents, ProfessionalHallEvents, ExtremeHallEvents),
// which EventData::AllEvents gathers. A mod's series joins the end of the league its file names ("r/beginner/beginner" or
// "beginner"; else the Beginner Hall), once as the script file that made EventData is read. The event's title is the text
// "EventName" of its series (the code without its last five characters), the page's name for it.

#include "gt4r/formats/db/mod_events.h"
#include "gt4r/menu/game_internal.h"
#include "gt4r/menu/runtime_internal.h"

#include <algorithm>

namespace gt4r::menu {

using script::Kind;
using script::Module;
using script::Value;

namespace {

const char* league_list(const std::string& league) {
    if (league.find("professional") != std::string::npos) return "ProfessionalHallEvents";
    if (league.find("extreme") != std::string::npos) return "ExtremeHallEvents";
    return "BeginnerHallEvents";
}

bool listed(const std::vector<Value>& items, const std::string& code, Runtime& rt) {
    for (size_t j = 1; j < items.size(); ++j) {
        const Value c = rt.vm().attribute(items[j], "race_code");
        if (c.kind == Kind::String && c.as_string() == code) return true;
    }
    return false;
}

} // namespace

void add_mod_events_to_lists(GameNatives& n, const std::shared_ptr<Module>&) {
    Database& d = n.db();
    if (!d.db || d.db->prologue() || !d.rt) return;
    Runtime& rt = *d.rt;
    for (const db::ModEventSeries& s : d.db->mod_events().series()) {
        rt.add_text("EventName", s.series, s.title);
        if (!s.description.empty()) rt.add_text("EventInfo", s.series, s.description);
    }
    const Value info = rt.vm().lookup("GTmodeProject::EventInfo");
    const Value all = rt.vm().lookup("GTmodeProject::EventData::AllEvents");
    if (info.is_nil() || all.is_nil()) return; // (Gran Turismo mode's script has not made its events yet)
    const std::vector<Value>* leagues = all.items();
    for (const db::ModEventSeries& s : d.db->mod_events().series()) {
        const std::string name = league_list(s.league);
        const Value list = rt.vm().lookup("GTmodeProject::EventData::" + name);
        std::vector<Value>* items = const_cast<std::vector<Value>*>(list.items());
        if (!items || listed(*items, s.item, rt)) continue;
        const Value a[2] = {Value::string(s.item), Value::integer(s32(s.fee))};
        items->push_back(rt.vm().call(info, a));
        // (AllEvents' own copy of the list, where it is not this array)
        for (size_t i = 0; leagues && i < leagues->size(); ++i) {
            std::vector<Value>* copy = const_cast<std::vector<Value>*>((*leagues)[i].items());
            if (copy && copy != items && !copy->empty() && !items->empty() && (*copy)[0].kind == Kind::String &&
                (*items)[0].kind == Kind::String && (*copy)[0].as_string() == (*items)[0].as_string() && !listed(*copy, s.item, rt))
                copy->push_back(items->back());
        }
    }
}

} // namespace gt4r::menu
