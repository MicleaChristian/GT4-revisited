#pragma once

// The movie faces of the running menus (MMovieFace): each shown face plays its movie with the
// engine's player, drawn in its place in the page; a movie that does not repeat calls the
// face's onMovieFinish when it ends. docs/formats/menu.md, "Movies".

#include "gt4r/app/expanded_film.h"
#include "gt4r/menu/faces_movie.h"
#include "gt4r/menu/runtime.h"
#include "video/movie_player.h"

#include <SDL3/SDL_render.h>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>

namespace gt3r {
class Vfs;
}

namespace gt4r {

class MenuMovies {
public:
    MenuMovies(SDL_Renderer* renderer, gt3r::Vfs& vfs, SDL_AudioDeviceID device, float volume = 1.0f) : r_(renderer), vfs_(vfs), device_(device), volume_(volume) {}
    ~MenuMovies();

    // The configuration's MpegRoot ("main"); "" : "preview".
    void set_root(const std::string& root) { root_ = root; }
    // Called with the face and the name of its function to call (onMovieFinish, a frame hook's).
    std::function<void(menu::LiveWidget& face, const std::string& function)> on_event;

    // Before the pages are drawn / after: the movies of faces not drawn in between are stopped.
    void begin_frame();
    void end_frame();
    // Draws a movie face (PageDrawer::draw_live).
    void draw(const menu::LiveWidget& face, const SDL_FRect& dst, float opacity);
    void stop_all();
    size_t playing() const { return movies_.size(); }
    const std::string& root() const { return root_; }
    // Whether films carry their alpha beside their colors (MMovieFace::expandAlpha).
    std::function<bool()> expand_alpha;
    // Another disc's files that hold a movie this disc lacks (nullptr: none). Gran Turismo 4 Spec II ships without the
    // course and car movies: they are played from a retail disc image the player also has.
    std::function<gt3r::Vfs*(const std::string& path)> other_disc;
    // The film of that kind drawn last this picture: its time (seconds; nullopt: none), and what a
    // car standing in it reflects.
    std::optional<double> film_time() const { return film_time_; }
    SDL_GPUTexture* film_reflection() const { return film_ && film_time_ ? film_->reflection() : nullptr; }

private:
    struct Playing {
        std::weak_ptr<script::Heap> face;
        std::string name;
        gt3r::video::MoviePlayer player;
        bool finish_told = false, seen = false, failed = false;
        long shown = -1; // the picture shown the last time
    };
    // Draws the face's part of a film whose alpha is beside its colors.
    void draw_film(Playing& m, const menu::LiveWidget& face, const SDL_FRect& dst, float opacity);
    std::unique_ptr<ExpandedFilm> film_;
    std::optional<double> film_time_;
    // The still for a movie from course.ipic while its first picture is decoded (nullptr: none).
    SDL_Texture* still(const std::string& name);

    SDL_Renderer* r_;
    gt3r::Vfs& vfs_;
    SDL_AudioDeviceID device_;
    float volume_; // the app's music volume
    std::string root_;
    std::map<const menu::LiveWidget*, std::unique_ptr<Playing>> movies_;
    bool stills_read_ = false;
    Bytes stills_;
    std::map<std::string, std::pair<u32, u32>> still_at_; // name -> offset, size
    std::map<std::string, SDL_Texture*> still_textures_;
};

} // namespace gt4r
