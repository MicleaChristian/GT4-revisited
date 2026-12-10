// The disc's side of online races, the menus' way to the lobby (online.h), and a race between copies without the lobby.
//
// config.ini [online] (the lobby's, screen_online_lobby.cpp): `server` the relay server (online_server: the offered one
// until the player chooses another or none), `port` the local network's, `name`, `course`, `laps`, `ghost_ms`, and the
// host's rules `tire_wear`, `boost`, `max_power`, `garage_cars`, `any_car`, `allowed_tires` (a mask of the tire kinds); our
// car `car`, `paint`, `tire` (its tire kind, -1 its own), `gearbox`, `asm`, `tcs`.
// GT4R_NET_LOOPBACK=1: nothing but this machine is asked or told (tests).
//
// GT4R_ONLINE="host,players=2,course=tsukuba,laps=2,car=<label>" / "join=127.0.0.1,car=<label>,name=Two" with
// --screen online: a race between copies without the menus (`server=127.0.0.1:47751,codefile=/tmp/code.txt`: through a
// relay server; `paint`, `tire`, `mt=1`, `races=2` more; `port`). The race itself reads GT4R_RACE as Drive does.

#include "gt4r/app/online.h"
#include "gt4r/net/version_check.h"

#include "base/config.h"
#include "base/file.h"
#include "base/log.h"
#include "gt4r/menu/game.h"
#include "gt4r/menu/runtime.h"
#include "gt4r/net/identity.h"
#include "gt4r/script/vm.h"
#include "gt4r/sim/program.h"
#include "gt4r/sim/session.h"
#include "net/relay_server.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <set>

namespace gt4r {

namespace {

using gt3r::net::Session;
namespace rv = gt3r::net;

bool loopback_only() {
    const char* e = std::getenv("GT4R_NET_LOOPBACK");
    return e && *e && *e != '0';
}

// The disc's side of the lobby.
struct OnlineDisc {
    std::string key;
    db::SpecDb* db = nullptr; // the database the builder is of (the mods' cars change it)
    sim::Program program;
    std::unique_ptr<net::CarBuilder> builder;
};
OnlineDisc& online_side() {
    static OnlineDisc d;
    return d;
}

// The player's unit of power (of PS): the game's option.
struct PowerUnit {
    float factor = 1;
    std::string name = "PS";
};
PowerUnit& power_unit() {
    static PowerUnit u;
    return u;
}

// Opens the host's session on the local network: the port asked for, or one of the next few.
bool host_lan(Session& s, int port, const std::string& name, std::string* error) {
    for (int i = 0; i < 4; ++i)
        if (s.host(u16(port + i), name, "", 0, error)) return true;
    return false;
}

} // namespace

std::string online_server(const gt3r::IniDocument& cfg) {
    const std::optional<std::string> s = cfg.get("online", "server");
    return s ? std::string(gt3r::trim(*s)) : std::string(kOfferedServer);
}

bool online_setup(App& app) {
#if defined(__SWITCH__)
    (void)app;
    return false; // (no online races on the Switch: the game finds no network adaptor, as a console without one)
#endif
    if (!app.disc() || !app.db() || !app.vfs()) return false;
    const std::optional<rv::OnlineDisc> disc = net::online_disc(app.disc()->info());
    if (!disc) return false;
    OnlineDisc& d = online_side();
    net::Lobby& l = net::lobby();
    if (d.key != app.disc()->info().digest || d.db != app.db()) {
        d.builder.reset();
        if (d.key != app.disc()->info().digest) try {
                d.program = sim::Program::load(*app.disc());
            } catch (const std::exception& e) {
                LOG_WARN("Online: the program: %s", e.what());
            }
        d.key = app.disc()->info().digest, d.db = app.db();
        if (d.program.known()) {
            gt3r::Vfs* vfs = app.vfs();
            d.builder = std::make_unique<net::CarBuilder>(*app.db(), d.program, [vfs](const std::string& path) { return vfs->read(path); });
        }
    }
    if (!d.builder) return false;
    if (loopback_only()) Session::set_advertise_lan(false);
    l.session().set_disc(*disc);
    net::name_the_game(l.session()); // (the game tag for the relay server: net/version_check.h)
    net::CarBuilder* b = d.builder.get();
    l.digest_car = [b](const net::CarChoice& c) { return b->digest(c); };
    l.check_car = [b](const net::CarChoice& c, const net::LobbyLimits& limits) { return net::limits_problem(*b, c, limits, power_unit().factor, power_unit().name); };
    db::SpecDb* sdb = app.db();
    l.build_car = [b, sdb](const net::CarChoice& c, const std::string& course) {
        const std::optional<sim::CourseRow> row = sim::course_row(*sdb, course);
        return b->raced(c, row ? row->kind : 0);
    };
    l.tires_of = [b](const net::CarChoice& c) { return b->tires(c); };
    l.tire_choices = [b](const net::CarChoice& c) { return b->tire_choices(c); };
    online_mod_cars(app, l);
    return true;
}

void online_power_unit(const menu::GameState& g) {
    const menu::GameState::Unit u = g.power_unit();
    power_unit() = {u.factor, u.name ? u.name : "PS"};
}

// ---- The menus' way to the lobby.

OnlineMenus::OnlineMenus(App& app, menu::Runtime& rt) : rt_(rt) {
    available_ = online_setup(app);
    rt_.network_adaptor = available_;
}

bool OnlineMenus::finished(App& app) {
    if (!available_ || !rt_.finished() || rt_.race_request() || rt_.is_prologue() || rt_.wanted_project() != "network") return false;
    if (!lobby_open_) {
        lobby_open_ = true;
        app.push(make_online_lobby_screen(app, rt_));
        return true;
    }
    // Back from the lobby: Arcade's pages.
    lobby_open_ = false;
    menu::GameState& g = rt_.game();
    g.next_menu_project = "arcade", g.next_menu_arg.clear();
    g.major_menu_project = "arcade", g.major_menu_page.clear(), g.major_menu_widget.clear();
    return false;
}

// ---- A race between copies without the menus.

namespace {

class OnlineScript : public Screen {
public:
    explicit OnlineScript(App& app) {
        std::string spec = std::getenv("GT4R_ONLINE") ? std::getenv("GT4R_ONLINE") : "host";
        net::CarChoice c;
        c.label = "nsx_r_02", c.tire = -1;
        std::string join, server, name = "One";
        int port = net::kLanPort;
        for (std::string_view kv : gt3r::split(spec, ',')) {
            const size_t eq = kv.find('=');
            const std::string k(gt3r::trim(kv.substr(0, eq))), v = eq == std::string_view::npos ? std::string() : std::string(gt3r::trim(kv.substr(eq + 1)));
            if (k == "host") host_ = true;
            else if (k == "join") join = v;
            else if (k == "name") name = v;
            else if (k == "players") players_ = std::clamp(std::atoi(v.c_str()), 1, net::kMaxLobbyPlayers);
            else if (k == "course") course_ = v;
            else if (k == "laps") rules_.laps = std::clamp(std::atoi(v.c_str()), 1, 99);
            else if (k == "wear") rules_.tire_wear = v != "0";
            else if (k == "boost") rules_.boost = std::atoi(v.c_str());
            else if (k == "car") c.label = v;
            else if (k == "paint") c.paint = u8(std::atoi(v.c_str()));
            else if (k == "tire") c.tire = std::atoi(v.c_str());
            else if (k == "mt") c.automatic = v == "0";
            else if (k == "asm") c.asm_on = v != "0";
            else if (k == "tcs") c.tcs_on = v != "0";
            else if (k == "server") server = v;
            else if (k == "codefile") code_file_ = v;
            else if (k == "port") port = std::atoi(v.c_str());
            else if (k == "races") races_ = std::atoi(v.c_str());
        }
        if (!online_setup(app)) {
            status_ = "no online races on this disc";
            return;
        }
        net::Lobby& l = net::lobby();
        c.digest = l.digest_car(c);
        if (!c.digest) {
            status_ = "this disc has no car " + c.label;
            LOG_WARN("Online script: %s", status_.c_str());
            return;
        }
        choice_ = c;
        name_ = name, server_ = server;
        std::string error;
        Session& s = l.session();
        bool ok = false;
        if (host_) ok = server.empty() ? host_lan(s, port, name, &error) : s.host_via(server, name, "", 0, &error);
        else if (!server.empty()) {
            waiting_code_ = true;
            return;
        } else ok = s.join(join.find(':') == std::string::npos ? join + ":" + std::to_string(port) : join, name, "", 0, &error);
        status_ = ok ? (host_ ? "hosting" : "joining") : error;
        if (ok) begin();
    }
    ~OnlineScript() override { net::lobby().end(); }

    void update(App& app, double) override {
        net::Lobby& l = net::lobby();
        if (waiting_code_) {
            const std::optional<Bytes> code = gt3r::read_host_file(code_file_);
            if (!code || code->size() < 8) return;
            std::string error;
            waiting_code_ = false;
            if (l.session().join_code(server_, std::string(gt3r::trim(std::string(code->begin(), code->end()))), name_, "", 0, &error)) begin();
            else status_ = error;
            return;
        }
        if (racing_) {
            racing_ = false;
            l.end_race();
            if (--races_ <= 0) {
                app.quit();
                return;
            }
            l.enter_sync();
            entered_ = true, told_ = false;
        }
        l.poll();
        if (const std::string why = l.take_error(); !why.empty()) status_ = why, LOG_WARN("Online script: %s", why.c_str());
        if (!l.active()) return;
        if (host_ && !code_file_.empty() && !code_written_ && !l.session().code().empty()) {
            const std::string& code = l.session().code();
            code_written_ = gt3r::write_host_file(code_file_, ByteSpan(reinterpret_cast<const u8*>(code.data()), code.size()));
        }
        if (!entered_) l.enter_sync(), entered_ = true;
        if (l.synced() && !told_) {
            told_ = true;
            l.change([&](net::Member& m) { m.choice = choice_, m.sequence = 8, m.rules = rules_; });
        }
        if (host_ && l.count() >= players_) l.want_race(course_);
        status_ = std::to_string(l.count()) + " players" + (l.host() ? ", waiting for " + l.waiting_for() : "");
        if (std::optional<net::OnlineRace> online = l.take_race()) {
            RaceStart start;
            start.course = online->course;
            const net::RaceCar& mine = online->cars[size_t(online->ours)];
            start.car = mine.label, start.paint = int(mine.paint), start.cars = int(online->cars.size()), start.laps = online->rules.laps;
            start.online = std::make_shared<const net::OnlineRace>(std::move(*online));
            racing_ = true;
            app.push(make_race_screen(app, start));
        }
    }
    void render(App&, Ui& ui) override {
        ui.header("ONLINE", host_ ? "host" : "guest");
        ui.text(24, 60, status_, colors::kText);
    }

private:
    void begin() {
        net::lobby().begin(name_);
        net::lobby().change([&](net::Member& m) { m.rules = rules_; });
    }
    bool host_ = false, waiting_code_ = false, racing_ = false, entered_ = false, told_ = false, code_written_ = false;
    int players_ = 2, races_ = 1;
    std::string course_ = "tsukuba", status_, server_, code_file_, name_;
    net::RaceRules rules_;
    net::CarChoice choice_;
};

} // namespace

std::unique_ptr<Screen> make_online_script_screen(App& app) { return std::make_unique<OnlineScript>(app); }

} // namespace gt4r
