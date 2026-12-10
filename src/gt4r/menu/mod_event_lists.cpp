// The mods' events (formats/db/mod_events.h) on Gran Turismo mode's league pages. A league page lists the script module
// EventData's arrays: [the page's name, EventInfo(race code), ...] (BeginnerHallEvents, ProfessionalHallEvents, ExtremeHallEvents),
// which EventData::AllEvents gathers. A mod's series joins the end of the league its file names ("r/beginner/beginner" or
// "beginner"; else the Beginner Hall), once as the script file that made EventData is read. The event's title is the text
// "EventName" of its series (the code without its last five characters), the page's name for it.
//
// The mods' events count for nothing of the game's own: Gran Turismo mode's script judges the completion
// (getRaceEventRecordStatistics) and the halls' locks (canEntryEndurance, canEntryGTWorldChamp, canEntryExtreme) over every
// event of the lists, so those functions run with the mods' events taken off the lists and put back after.

#include "gt4r/formats/db/mod_events.h"
#include "gt4r/menu/game_internal.h"
#include "gt4r/menu/runtime_internal.h"

#include <algorithm>
#include <set>

namespace gt4r::menu {

using script::Kind;
using script::Module;
using script::Value;

namespace {

const char* league_list(const std::string& league) {
    const db::ModEventHall h = db::mod_event_hall(league);
    return h == db::ModEventHall::Professional ? "ProfessionalHallEvents" : h == db::ModEventHall::Extreme ? "ExtremeHallEvents" : "BeginnerHallEvents";
}

bool listed(const std::vector<Value>& items, const std::string& code, Runtime& rt) {
    for (size_t j = 1; j < items.size(); ++j) {
        const Value c = rt.vm().attribute(items[j], "race_code");
        if (c.kind == Kind::String && c.as_string() == code) return true;
    }
    return false;
}

// The script's arrays the mods' events are on: the halls' lists and AllEvents' lists.
std::vector<std::vector<Value>*> event_lists(Runtime& rt) {
    std::vector<std::vector<Value>*> out;
    auto add = [&out](const Value& v) {
        std::vector<Value>* items = const_cast<std::vector<Value>*>(v.items());
        if (items && std::find(out.begin(), out.end(), items) == out.end()) out.push_back(items);
    };
    for (const char* name : {"BeginnerHallEvents", "ProfessionalHallEvents", "ExtremeHallEvents"})
        add(rt.vm().lookup(std::string("GTmodeProject::EventData::") + name));
    if (const std::vector<Value>* leagues = rt.vm().lookup("GTmodeProject::EventData::AllEvents").items())
        for (const Value& l : *leagues) add(l);
    return out;
}

// The lists as they were, put back once the function has answered, or when its call is dropped (the script failed).
struct Restore {
    std::vector<std::pair<std::vector<Value>*, std::vector<Value>>> lists;
    void put_back() {
        for (auto& [list, items] : lists) *list = std::move(items);
        lists.clear();
    }
    ~Restore() { put_back(); }
};

// The functions that judge the game's progress over the lists, each wrapped to run without the mods' events (once a load of
// the script: a function already wrapped is a native).
void keep_out_of_progress(Runtime& rt, std::shared_ptr<const std::set<std::string>> codes) {
    const std::shared_ptr<Module> m = rt.vm().lookup("GTmodeProject").as<Module>();
    if (!m) return;
    Runtime* r = &rt;
    for (const char* name : {"getRaceEventRecordStatistics", "canEntryEndurance", "canEntryGTWorldChamp", "canEntryExtreme"}) {
        const std::shared_ptr<script::Variable> v = m->find(name);
        const std::shared_ptr<script::Function> was = v ? v->value.as<script::Function>() : nullptr;
        if (!was || was->native) continue;
        const Value original = v->value;
        v->value = script::Vm::native(name, [r, codes, original](script::Vm& vm, const Value&, script::Args a) {
            auto kept = std::make_shared<Restore>();
            for (std::vector<Value>* list : event_lists(*r)) {
                std::vector<Value> without;
                for (size_t j = 0; j < list->size(); ++j) {
                    const Value c = j == 0 ? Value{} : vm.attribute((*list)[j], "race_code");
                    if (c.kind != Kind::String || !codes->count(c.as_string())) without.push_back((*list)[j]);
                }
                if (without.size() == list->size()) continue;
                kept->lists.emplace_back(list, std::move(*list));
                *list = std::move(without);
            }
            vm.then_call(original, std::vector<Value>(a.begin(), a.end()), [kept](script::Vm&, const Value& result) {
                kept->put_back();
                return result;
            });
            return Value{};
        });
    }
}

// The events' prize cars: entries of PresentData's lists as the disc's own events' (condition "win", the event's code, "car",
// the car's label, its paint + 1 or "-"), which the map's present page gives once the event is won.
void add_prize_cars(GameNatives& n, Runtime& rt) {
    const std::shared_ptr<Module> data = rt.vm().lookup("GTmodeProject::PresentData").as<Module>();
    if (!data) return;
    auto list = [&](const char* name) -> std::vector<Value>* {
        const std::shared_ptr<script::Variable> v = data->find(name);
        return v ? const_cast<std::vector<Value>*>(v->value.items()) : nullptr;
    };
    std::vector<Value>*condition = list("condition_carlist"), *detail = list("detail_carlist"), *type = list("type_carlist"),
                       *content = list("content_carlist"), *content2 = list("content2_carlist");
    if (!condition || !detail || !type || !content || !content2) return;
    if (!n.mod_presents.empty() && condition->size() == n.disc_presents + n.mod_presents.size()) return; // (on them already)
    n.disc_presents = condition->size(), n.mod_presents.clear();
    for (const db::ModEventSeries& s : n.db().db->mod_events().series()) {
        if (s.prize_cars.empty()) continue;
        const auto& [car, paint] = s.prize_cars.front();
        const std::string key = "present:" + s.item;
        condition->push_back(Value::string("win")), detail->push_back(Value::string(s.item)), type->push_back(Value::string("car"));
        content->push_back(Value::string(car)), content2->push_back(Value::string(paint < 0 ? "-" : std::to_string(paint + 1)));
        n.mod_presents.push_back(key);
    }
    for (const char* count : {"condition_carnum", "detail_carnum", "type_carnum", "content_carnum", "content2_carnum"})
        if (const std::shared_ptr<script::Variable> v = data->find(count)) v->value = Value::integer(s32(condition->size()));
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
    add_prize_cars(n, rt);
    const Value info = rt.vm().lookup("GTmodeProject::EventInfo");
    const Value all = rt.vm().lookup("GTmodeProject::EventData::AllEvents");
    if (info.is_nil() || all.is_nil()) return; // (Gran Turismo mode's script has not made its events yet)
    const std::vector<Value>* leagues = all.items();
    for (const db::ModEventSeries& s : d.db->mod_events().series()) {
        const std::string name = league_list(s.league);
        const Value list = rt.vm().lookup("GTmodeProject::EventData::" + name);
        std::vector<Value>* items = const_cast<std::vector<Value>*>(list.items());
        if (!items || listed(*items, s.item, rt)) continue;
        const Value a[1] = {Value::string(s.item)}; // (no entry fee: the disc's events pass none)
        items->push_back(rt.vm().call(info, a));
        // (AllEvents' own copy of the list, where it is not this array)
        for (size_t i = 0; leagues && i < leagues->size(); ++i) {
            std::vector<Value>* copy = const_cast<std::vector<Value>*>((*leagues)[i].items());
            if (copy && copy != items && !copy->empty() && !items->empty() && (*copy)[0].kind == Kind::String &&
                (*items)[0].kind == Kind::String && (*copy)[0].as_string() == (*items)[0].as_string() && !listed(*copy, s.item, rt))
                copy->push_back(items->back());
        }
    }
    auto codes = std::make_shared<std::set<std::string>>();
    for (const db::ModEventSeries& s : d.db->mod_events().series()) codes->insert(s.item);
    if (!codes->empty()) keep_out_of_progress(rt, std::move(codes));
}

} // namespace gt4r::menu
