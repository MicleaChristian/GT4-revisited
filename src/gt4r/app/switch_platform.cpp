// Nintendo Switch (docs/SWITCH.md): what the port needs beside the game's own code.
//
// The throw trace, for test builds (-DGT4R_SWITCH_THROW_TRACE=ON): where each C++ exception is thrown from, in the log
// (linked with -Wl,--wrap=__cxa_throw). The addresses are the program's: subtract `self` less the address of
// __wrap___cxa_throw in gt4r.elf, then addr2line.
#if defined(__SWITCH__) && defined(GT4R_SWITCH_THROW_TRACE)
#include "base/log.h"

#include <cstdint>
#include <typeinfo>

extern "C" {
[[noreturn]] void __real___cxa_throw(void* thrown, std::type_info* type, void (*destructor)(void*));
[[noreturn]] void __wrap___cxa_throw(void* thrown, std::type_info* type, void (*destructor)(void*)) {
    const auto self = reinterpret_cast<std::uintptr_t>(&__wrap___cxa_throw);
    const auto r0 = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
    void** fp = static_cast<void**>(__builtin_frame_address(0));
    std::uintptr_t r[4] = {};
    for (int i = 0; i < 4 && fp && fp[0]; ++i) {
        fp = static_cast<void**>(fp[0]);
        r[i] = reinterpret_cast<std::uintptr_t>(fp[1]);
    }
    LOG_INFO("throw %s: self=%llx ra=%llx %llx %llx %llx %llx", type ? type->name() : "?", (unsigned long long)self, (unsigned long long)r0,
             (unsigned long long)r[0], (unsigned long long)r[1], (unsigned long long)r[2], (unsigned long long)r[3]);
    __real___cxa_throw(thrown, type, destructor);
}
}
#endif

// What the C++ library's file calls do on this device, logged at start when the data folder holds a file "nxprobe.on".
#if defined(__SWITCH__)
#include "base/log.h"

#include <SDL3/SDL.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace gt4r {
void nx_fs_probe(const std::string& dir) {
    namespace fs = std::filesystem;
    if (!SDL_GetPathInfo((dir + "nxprobe.on").c_str(), nullptr)) return;
    std::error_code ec;
    const std::string d = dir + "nxprobe/a/b/";
    const bool made = fs::create_directories(d, ec);
    LOG_INFO("nxprobe: fs::create_directories(%s) = %d, error %d %s", d.c_str(), int(made), ec.value(), ec.message().c_str());
    const bool sdl_made = SDL_CreateDirectory((dir + "nxprobe/c/d").c_str());
    LOG_INFO("nxprobe: SDL_CreateDirectory nested = %d %s", int(sdl_made), sdl_made ? "" : SDL_GetError());
    const std::string base = SDL_GetPathInfo(d.c_str(), nullptr) ? d : dir;
    for (int pass = 0; pass < 2; ++pass) {
        {
            std::ofstream out(base + "t.new", std::ios::binary | std::ios::trunc);
            out << "probe" << pass;
            LOG_INFO("nxprobe: pass %d ofstream ok = %d", pass, int(bool(out)));
        }
        ec.clear();
        fs::rename(base + "t.new", base + "t.bin", ec);
        LOG_INFO("nxprobe: pass %d fs::rename (%s) error %d %s", pass, pass ? "over a file" : "new name", ec.value(), ec.message().c_str());
        if (ec) {
            const bool r = SDL_RenamePath((base + "t.new").c_str(), (base + "t.bin").c_str());
            LOG_INFO("nxprobe: pass %d SDL_RenamePath = %d %s", pass, int(r), r ? "" : SDL_GetError());
        }
    }
    ec.clear();
    const bool copied = fs::copy_file(base + "t.bin", base + "t.copy", fs::copy_options::overwrite_existing, ec);
    LOG_INFO("nxprobe: fs::copy_file = %d, error %d %s", int(copied), ec.value(), ec.message().c_str());
    ec.clear();
    fs::copy(dir + "nxprobe/a", dir + "nxprobe/e", fs::copy_options::recursive, ec);
    LOG_INFO("nxprobe: fs::copy of a folder: error %d %s; the copy's file is there = %d", ec.value(), ec.message().c_str(),
             int(SDL_GetPathInfo((dir + "nxprobe/e/b/t.bin").c_str(), nullptr)));
    ec.clear();
    const fs::path canon = fs::canonical(dir + "nxprobe/a", ec);
    LOG_INFO("nxprobe: fs::canonical = %s, error %d %s", canon.string().c_str(), ec.value(), ec.message().c_str());
    ec.clear();
    const bool is_dir = fs::is_directory(dir, ec);
    LOG_INFO("nxprobe: fs::is_directory(%s) = %d error %d; exists(file) = %d", dir.c_str(), int(is_dir), ec.value(), int(fs::exists(base + "t.bin", ec)));
    int n = 0;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) ++n;
    LOG_INFO("nxprobe: directory_iterator saw %d entries, error %d %s", n, ec.value(), ec.message().c_str());
    fs::remove_all(dir + "nxprobe", ec);
    LOG_INFO("nxprobe: removed its folder, error %d %s", ec.value(), ec.message().c_str());
}
} // namespace gt4r
#endif

// The Switch's rename() does not replace a file that is there (the SD card's file system refuses), and every save is
// written beside the old file and renamed over it: the old file is removed first, then the rename done again.
// (Linked with -Wl,--wrap=rename, so the C++ library's and SDL's calls come here too.)
#if defined(__SWITCH__)
#include <cstdio>
#include <sys/stat.h>
#include <unistd.h>

extern "C" {
int __real_rename(const char* from, const char* to);
int __wrap_rename(const char* from, const char* to) {
    const int first = __real_rename(from, to);
    if (first == 0) return 0;
    struct stat source {}, target {};
    if (stat(from, &source) != 0 || stat(to, &target) != 0 || !S_ISREG(source.st_mode) || !S_ISREG(target.st_mode)) return first;
    if (unlink(to) != 0) return first;
    return __real_rename(from, to);
}
}
#endif

// The Switch has no file permissions: chmod and fchmod answer "Function not implemented", and the C++ library's file copy
// (std::filesystem::copy_file, which the save editor's backup uses) gives the copy its source's permissions and fails on
// that. They do nothing here and succeed. (Linked with -Wl,--wrap=chmod and -Wl,--wrap=fchmod.)
#if defined(__SWITCH__)
#include <sys/types.h>

extern "C" {
int __wrap_chmod(const char*, mode_t) { return 0; }
int __wrap_fchmod(int, mode_t) { return 0; }
}
#endif

// The HOME button and the power button: the system's messages, handled every frame by the game itself. (SDL's event pump
// calls appletMainLoop too; the owner's console still ignored both buttons, 2026-12-11.) The focus handling mode is
// libnx's default made explicit: suspended while the HOME menu is open or the console sleeps. Each message is logged
// ("Applet: ..."), so a run that still ignores the buttons shows whether the system sent anything.
#if defined(__SWITCH__)
#include "base/log.h"

#include <switch.h>

namespace {
AppletHookCookie g_applet_cookie;
void applet_hook(AppletHookType hook, void*) {
    switch (hook) {
    case AppletHookType_OnFocusState: LOG_INFO("Applet: focus %d", int(appletGetFocusState())); break;
    case AppletHookType_OnOperationMode: LOG_INFO("Applet: operation mode %d", int(appletGetOperationMode())); break;
    case AppletHookType_OnPerformanceMode: LOG_INFO("Applet: performance mode %d", int(appletGetPerformanceMode())); break;
    case AppletHookType_OnExitRequest: LOG_INFO("Applet: exit requested"); break;
    case AppletHookType_OnResume: LOG_INFO("Applet: resumed"); break;
    case AppletHookType_OnCaptureButtonShortPressed: LOG_INFO("Applet: capture button"); break;
    case AppletHookType_OnAlbumScreenShotTaken: break;
    case AppletHookType_RequestToDisplay: LOG_INFO("Applet: request to display"); break;
    default: LOG_INFO("Applet: hook %d", int(hook)); break;
    }
}
} // namespace

namespace gt4r {

void nx_applet_setup() {
    const Result rc = appletSetFocusHandlingMode(AppletFocusHandlingMode_SuspendHomeSleep);
    appletHook(&g_applet_cookie, applet_hook, nullptr);
    LOG_INFO("Applet: type %d, focus handling %s (0x%x), focus %d", int(appletGetAppletType()), R_SUCCEEDED(rc) ? "set" : "not set",
             unsigned(rc), int(appletGetFocusState()));
}

// False when the system asks the program to end.
bool nx_applet_pump() { return appletMainLoop(); }

} // namespace gt4r
#endif
