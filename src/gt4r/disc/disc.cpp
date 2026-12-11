#include "gt4r/disc/disc.h"

#include "base/config.h"
#include "base/file.h"
#include "base/log.h"
#include "base/sha256.h"
#include "disc/chd_image.h"
#include "disc/disc.h"
#include "gt4r/disc/archive_index.h"

#include <algorithm>
#include <set>

namespace gt4r {

namespace {

struct KnownDisc {
    const char* serial;
    const char* version;
    Game game;
    const char* description;
    const char* digest; // DiscInfo::digest of the release's own files
};

// Discs this project has been tested against. Add entries as they are verified.
constexpr KnownDisc kKnownDiscs[] = {
    {"SCUS_973.28", "1.01", Game::GT4, "Gran Turismo 4 (NTSC-U/C)", "878407142121eb90"},
    {"SCUS_973.28", "2.00", Game::GT4, "Gran Turismo 4 (NTSC-U/C)", "fbbcf3700a4a78f2"}, // v1.01's program (docs/FORMATS.md)
    {"SCPS_150.55", "1.01", Game::Prologue, "Gran Turismo 4 Prologue (NTSC-J)", "5f9c96f1934fd29e"},
    {"SCAJ_200.66", "1.00", Game::Prologue, "Gran Turismo 4 Prologue (Asia, Traditional Chinese)", "6e8b6efd49a1aca8"},
    {"SCES_517.19", "1.00", Game::GT4, "Gran Turismo 4 (PAL)", "a8714c908d9e4490"},
    {"SCPS_170.01", "1.05", Game::GT4, "Gran Turismo 4 (NTSC-J)", "27122d15e9ba6dd7"},
    {"SCKA_300.01", "1.00", Game::GT4, "Gran Turismo 4 (Korea)", "e399cfcfafd7431d"},
    {"SCCS_600.02", "1.00", Game::GT4, "Gran Turismo 4 (China, Simplified Chinese)", "facdb710614fab34"},
    {"SCAJ_300.07", "1.01", Game::GT4, "Gran Turismo 4 (Asia, Traditional Chinese)", "75a1eb8db010e435"},
    // Gran Turismo 4 Spec II, a mod of the GT4 Online Public Beta (SCUS-97436, no CORE.GT4): v1.08's files (docs/SPEC2.md).
    {"SCUS_974.36", "1.00", Game::GT4, "Gran Turismo 4 Spec II (NTSC-U/C)", "ebc5ab4cbc603ddd"},
};

// Gran Turismo 4 Spec II keeps the retail game's sound files in other folders (its program reads /sound_gt/... and
// carsound/...): each is also listed at the path the retail game's has, so the readers of those find them. A path the
// disc already has stays its own.
struct PathAlias {
    const char* from; // a file, or a folder ending in '/'
    const char* to;
};
constexpr PathAlias kSpec2Aliases[] = {
    // engine/, normal0-3/, turbo0-3/: read as the retail program does (ENGINE +0x18, MUFFLER +6, +4 with a turbine kit).
    // exh0-3/ are v2.00's normal/turbo files again, by engine sound id; v1.08's program never opens them.
    {"carsound/", "sound/"},
    {"sound_gt/sound/se.inf", "sound/gt4se.inf"}, // (the effect index Spec II's program reads; v2.00 has both names)
    {"sound_gt/sound/", "sound/"},      // gt4race.ins, gt4race2.ins, gt4count.ins, roadnoiz.es, sdvol.dat (Spec II's own)
    {"sound_gt/spu/", "music/"},        // <region>/mid.inf, *.ins, *.sqt
    {"sound_gt/ads/", "bgm/"},          // <region>/: the race music (v2.00's bgm/<region>, ads.inf its index)
};

// A plain ELF (the boot file of a disc without CORE.GT4) as an unpacked program: its loaded segments laid out from the
// lowest address, in the file's order (a later segment over an earlier one: Spec II's .plugin lies inside .data).
gt3r::CoreImage elf_image(ByteSpan elf) {
    if (elf.size() < 0x34 || rd32(elf, 0) != 0x464C457Fu || elf[4] != 1 || elf[5] != 1) throw FormatError("boot file: not a 32-bit little-endian ELF");
    const u32 phoff = rd32(elf, 0x1C), phentsize = rd16(elf, 0x2A), phnum = rd16(elf, 0x2C);
    if (phentsize < 0x20 || phnum == 0 || phnum > 64 || phoff + u64(phnum) * phentsize > elf.size()) throw FormatError("boot file: bad program headers");
    struct Segment {
        u32 offset, vaddr, filesz;
    };
    std::vector<Segment> segs;
    u32 lo = ~0u, hi = 0;
    for (u32 i = 0; i < phnum; ++i) {
        const size_t h = phoff + size_t(i) * phentsize;
        if (rd32(elf, h) != 1) continue; // PT_LOAD
        const Segment g{rd32(elf, h + 4), rd32(elf, h + 8), rd32(elf, h + 0x10)};
        if (g.filesz == 0) continue;
        if (u64(g.offset) + g.filesz > elf.size()) throw FormatError("boot file: segment past the end");
        segs.push_back(g);
        lo = std::min(lo, g.vaddr), hi = std::max(hi, g.vaddr + g.filesz);
    }
    if (segs.empty() || hi <= lo || hi - lo > 0x02000000) throw FormatError("boot file: segments out of range");
    gt3r::CoreImage img;
    img.entry_point = rd32(elf, 0x18);
    img.load_address = lo;
    img.image_size = hi - lo;
    img.program.assign(hi - lo, 0);
    for (const Segment& g : segs) std::copy_n(elf.begin() + g.offset, g.filesz, img.program.begin() + (g.vaddr - lo));
    return img;
}

} // namespace

const char* game_name(Game g) { return g == Game::Prologue ? "Gran Turismo 4 Prologue" : "Gran Turismo 4"; }

namespace {

// The player's messages for a file that cannot be played: what it is and what to do.
struct DiscMessage : FormatError {
    using FormatError::FormatError;
};
std::string missing_file_message(const std::string& path) {
    return gt3r::host_path_exists(path) ? "This file could not be read: " + path + ". Check that it can be opened, then choose it again."
                                        : "This file is not there: " + path + ". It may have been moved or renamed, or be on a drive that is not connected.";
}
const char* const kNotADiscImage = "This file is not a disc image. Choose an .iso or .chd image made from your Gran Turismo 4 disc.";
const char* const kOtherGame = "This is not a Gran Turismo 4 disc image. Choose an image made from your Gran Turismo 4 or Gran Turismo 4 Prologue disc.";
const char* const kGt3Disc = "This is a Gran Turismo 3 A-Spec or Gran Turismo Concept disc image (GT3 Revisited plays those). Choose an image made from your Gran Turismo 4 or Gran Turismo 4 Prologue disc.";
const char* const kUnreadable = "This Gran Turismo 4 disc image could not be read: it may be damaged. Make the image again from your disc.";

} // namespace

// An image whose files cannot be read because it is cut short says that; a file that is no disc
// image, or another game's, says so in the player's words (the reason itself goes to the log).
std::unique_ptr<Disc> Disc::open(const std::string& path) {
    std::string problem;
    try {
        return open_image(path, problem);
    } catch (const DiscMessage&) {
        throw;
    } catch (const std::exception& e) {
        LOG_WARN("%s: %s", path.c_str(), e.what());
        throw FormatError(problem.empty() ? kUnreadable : problem);
    }
}

std::unique_ptr<Disc> Disc::open_image(const std::string& path, std::string& problem) {
    std::unique_ptr<Disc> disc(new Disc());
    auto file = gt3r::File::open(path);
    if (!file) throw DiscMessage(missing_file_message(path));
    try {
        // By content: a picked file's path often has no extension.
        if (gt3r::ChdImage::is_chd(*file)) disc->file_ = gt3r::ChdImage::open(std::move(file));
        else disc->file_ = std::move(file);
        disc->layers_ = gt3r::iso_layers(*disc->file_); // one file system, or one per layer
    } catch (const std::exception& e) {
        LOG_WARN("%s: %s", path.c_str(), e.what());
        throw DiscMessage(kNotADiscImage);
    }
    gt3r::Reader& image = *disc->file_;

    DiscInfo& info = disc->info_;
    info.volume_id = disc->layers_[0]->volume_id();
    u64 volume_end = 0;
    for (const auto& l : disc->layers_) volume_end = std::max(volume_end, l->base_sector() * gt3r::kSectorSize + l->volume_bytes());
    problem = info.problem = gt3r::incomplete_image(image.size(), volume_end);
    if (!info.problem.empty()) LOG_WARN("%s (%s)", info.problem.c_str(), path.c_str());
    if (auto cnf = disc->find_file("SYSTEM.CNF")) {
        const Bytes b = cnf->first->read(cnf->second);
        const gt3r::IniDocument doc = gt3r::IniDocument::parse(std::string_view(reinterpret_cast<const char*>(b.data()), b.size()));
        std::string boot = doc.get("", "BOOT2").value_or(""); // "cdrom0:\SCUS_973.28;1"
        if (auto bs = boot.find_last_of("\\/:"); bs != std::string::npos) boot = boot.substr(bs + 1);
        if (auto semi = boot.find(';'); semi != std::string::npos) boot.resize(semi);
        info.serial = boot;
        info.version = doc.get("", "VER").value_or("");
        info.video = doc.get("", "VMODE").value_or("");
    }

    // The volumes: every *.VOL in the layers' roots with the volume magic, in layer order.
    const auto core = disc->find_file("CORE.GT4");
    // Without CORE.GT4, the boot file when it is a plain ELF (Gran Turismo 4 Spec II).
    std::optional<std::pair<gt3r::Iso9660*, gt3r::Iso9660::Entry>> boot;
    if (!core && !info.serial.empty())
        if (auto e = disc->find_file(info.serial); e && e->second.size >= 0x34 && rd32(image.read_at(e->first->offset(e->second), 4), 0) == 0x464C457Fu)
            boot = e;
    gt3r::Sha256 hash;
    if (core) hash.update(core->first->read(core->second));
    else if (boot) hash.update(boot->first->read(boot->second));
    std::vector<ImageFile> files;
    std::set<std::string> seen;
    for (gt3r::Iso9660* fs : disc->file_systems())
        for (const gt3r::Iso9660::Entry& e : fs->list("")) {
            const std::string name = gt3r::to_lower(e.name);
            if (e.is_dir || name.size() < 4 || name.compare(name.size() - 4, 4, ".vol") != 0 || e.size < 0x14) continue;
            const u64 base = fs->offset(e);
            // A dual-layer disc's volume reaches to the end of its layer whatever size its entry gives.
            const u64 length = std::min<u64>(e.size, image.size() > base ? image.size() - base : 0);
            if (rd32(image.read_at(base, 4), 0) != ArchiveIndex::kMagic) continue;
            VolumeInfo v;
            v.name = e.name, v.offset = base, v.size = length;
            std::vector<ArchiveFile> listed;
            if (ArchiveIndex::find(image, base, length)) {
                ArchiveIndex index = ArchiveIndex::read(image, base, length);
                hash.update(image.read_at(base + index.offset, index.size));
                v.paged = true;
                if (front_table_size(image, base, length)) {
                    try {
                        v.unused_entries = read_front_table(image, base, length, false).size();
                    } catch (const FormatError&) { // a table the game never reads need not be whole
                    }
                }
                listed = std::move(index.files);
            } else {
                hash.update(image.read_at(base, front_table_size(image, base, length)));
                listed = read_front_table(image, base, length);
            }
            for (ArchiveFile& f : listed) {
                if (!seen.insert(f.path).second) continue; // a path an earlier volume has stays that volume's
                files.push_back({std::move(f.path), base + f.offset, f.size, f.stored_size, f.packed, u8(disc->volumes_.size())});
                ++v.files;
            }
            LOG_INFO("%s: %zu files (%s)", v.name.c_str(), v.files, v.paged ? "paged index" : "front table");
            disc->volumes_.push_back(std::move(v));
        }
    if ((!core && !boot) || disc->volumes_.empty()) {
        LOG_WARN("%s: no CORE.GT4 and GT4.VOL (%s)", path.c_str(), info.serial.empty() ? "no SYSTEM.CNF" : info.serial.c_str());
        throw DiscMessage(disc->find_file("CORE.GT3") ? kGt3Disc : kOtherGame);
    }
    {
        const std::array<u8, 32> d = hash.finish();
        static constexpr char kHex[] = "0123456789abcdef";
        for (size_t i = 0; i < 8; ++i) info.digest += kHex[d[i] >> 4], info.digest += kHex[d[i] & 15];
    }

    // The game: Gran Turismo 4's volumes have a paged index, Prologue's are read from their front table.
    info.game = disc->volumes_[0].paged ? Game::GT4 : Game::Prologue;
    info.description = std::string("Unverified ") + game_name(info.game) + " disc";
    if (boot) {
        info.program_file = info.serial;
        info.plain_program = true;
        // Spec II: SCUS-97436's serial with a Gran Turismo 4 volume and no CORE.GT4 (the GT4 Online Public Beta it is
        // built on has neither a known release of its own here).
        info.spec2 = info.serial == "SCUS_974.36" && info.game == Game::GT4;
        if (info.spec2) info.description = "Unverified Gran Turismo 4 Spec II disc";
    }
    // (a release may be listed more than once, by each of its versions' files: a match on any is the release's own)
    bool listed = false;
    for (const KnownDisc& k : kKnownDiscs)
        if (info.serial == k.serial && info.version == k.version) {
            info.game = k.game;
            if (!info.verified) info.description = k.description;
            listed = true;
            if (info.digest == k.digest) info.verified = true;
        }
    info.modified = listed && !info.verified;
    if (info.modified) LOG_WARN("Disc %s v%s: files differ from the release's (a modified copy)", info.serial.c_str(), info.version.c_str());
    else if (!info.verified) LOG_WARN("Disc %s v%s has not been verified; continuing", info.serial.c_str(), info.version.c_str());
    info.key = gt3r::short_serial(info.serial);
    if (info.key.empty()) info.key = "disc-" + info.digest.substr(0, 8);
    // The region by the serial's letters (each program names its own: "us" 0x68BB20 in SCUS-97328, "uk" in SCES-51719, "jp"
    // in SCPS-17001, "kr" 0x68BAA0 in SCKA-30001, "cn" 0x68E9A0 in SCCS-60002, "tw" 0x682420
    // in SCAJ-30007, 0x475400 in SCAJ-20066), the card folder's letters likewise (0x1CC958: "BA", "BE", "BI", both SCAJ releases' too; Korea's
    // "BK" 0x68BA78, the Simplified Chinese release's "BC" 0x68E978).
    const std::string letters = info.serial.substr(0, 4);
    const bool traditional_chinese = letters == "SCAJ";
    const bool europe = letters == "SCES" || letters == "SLES", japan = letters == "SCPS" || letters == "SLPS" || traditional_chinese;
    const bool korea = letters == "SCKA" || letters == "SLKA", simplified_chinese = letters == "SCCS";
    info.region = europe ? "uk" : traditional_chinese ? "tw" : japan ? "jp" : korea ? "kr" : simplified_chinese ? "cn" : "us";
    info.language = europe ? "GB" : traditional_chinese ? "TW" : japan ? "JP" : korea ? "KR" : simplified_chinese ? "CN" : "US";
    info.product = std::string(europe ? "BE" : japan ? "BI" : korea ? "BK" : simplified_chinese ? "BC" : "BA") + (gt3r::short_serial(info.serial).empty() ? "SCUS-97328" : gt3r::short_serial(info.serial));

    if (info.spec2) {
        std::set<std::string> paths;
        for (const ImageFile& f : files) paths.insert(f.path);
        const size_t n = files.size();
        size_t added = 0;
        for (size_t i = 0; i < n; ++i)
            for (const PathAlias& a : kSpec2Aliases) {
                const std::string from = a.from;
                const bool folder = from.back() == '/';
                if (folder ? files[i].path.compare(0, from.size(), from) != 0 : files[i].path != from) continue;
                std::string to = std::string(a.to) + (folder ? files[i].path.substr(from.size()) : std::string());
                if (paths.insert(to).second) {
                    ImageFile copy = files[i];
                    copy.path = std::move(to);
                    files.push_back(std::move(copy));
                    ++added;
                }
                break;
            }
        LOG_INFO("Spec II: %zu files also listed at the retail game's sound paths", added);
    }
    disc->image_ = std::make_unique<ArchiveImage>(image, std::move(files));
    for (size_t i = 0; i < disc->image_->files().size(); ++i) disc->by_path_[disc->image_->files()[i].path] = i;
    disc->volume_ = std::make_unique<gt3r::Volume>(*disc->image_, 0, disc->image_->size(), "The disc's volumes"); // (its name in the engine's log lines and errors)
    Disc* d = disc.get();
    disc->volume_->set_program_reader([d] { return d->read_program(); });
    disc->volume_->set_identity(info.key, info.serial);
    LOG_INFO("Opened %s (%s, %s v%s, %s, files %s)", path.c_str(), info.description.c_str(), info.serial.c_str(),
             info.version.c_str(), info.video.c_str(), info.digest.c_str());
    return disc;
}

const ImageFile* Disc::file(const std::string& path) const {
    const auto it = by_path_.find(path);
    return it == by_path_.end() ? nullptr : &image_->files()[it->second];
}

Bytes Disc::read_program() {
    const auto core = find_file(info_.program_file);
    if (!core) throw FormatError(info_.program_file + " missing");
    return core->first->read(core->second);
}

namespace {

std::shared_ptr<const gt3r::CoreImage> unpack(const Bytes& core, bool elf) {
    return std::make_shared<const gt3r::CoreImage>(elf ? elf_image(core) : gt3r::CoreImage::decode(core));
}

} // namespace

void Disc::prepare_program() {
    std::lock_guard lock(program_mutex_);
    if (program_.valid()) return;
    try {
        program_ = std::async(std::launch::async, [core = read_program(), elf = info_.plain_program] { return unpack(core, elf); }).share();
    } catch (const std::exception&) {
        // (no program, or no thread: program_image() says so, or does it)
    }
}

std::shared_ptr<const gt3r::CoreImage> Disc::program_image() {
    std::shared_future<std::shared_ptr<const gt3r::CoreImage>> work;
    {
        std::lock_guard lock(program_mutex_);
        if (!program_.valid()) program_ = std::async(std::launch::deferred, [core = read_program(), elf = info_.plain_program] { return unpack(core, elf); }).share();
        work = program_;
    }
    return work.get();
}

std::vector<gt3r::Iso9660*> Disc::file_systems() const {
    std::vector<gt3r::Iso9660*> v;
    for (const auto& l : layers_) v.push_back(l.get());
    return v;
}

std::optional<std::pair<gt3r::Iso9660*, gt3r::Iso9660::Entry>> Disc::find_file(const std::string& path) const {
    for (gt3r::Iso9660* fs : file_systems())
        if (auto e = fs->find(path)) return std::make_pair(fs, *e);
    return std::nullopt;
}

} // namespace gt4r
