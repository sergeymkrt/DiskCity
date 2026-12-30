// Типы, старые файлы и кэш: всё по списку файлов, без настоящего диска.
#include "../app/demo.hpp"
#include "check.hpp"

#include <diskcity/overview.hpp>
#include <diskcity/text.hpp>

#include <algorithm>
#include <chrono>
#include <map>

using namespace diskcity;

namespace {

constexpr std::int64_t kNow = 1800000000, kYear = 31556952;
constexpr std::uint64_t kMb = 1 << 20;

struct File {
    std::u16string path; // от корня, через «\»
    std::uint64_t size = kMb;
    int years = 0;
};

struct Folder {
    std::map<std::u16string, Folder> folders;
    std::vector<std::pair<std::u16string, File>> files;
};

Tree make(std::u16string_view root, const std::vector<File>& files) {
    Folder top;
    for (const File& f : files) {
        Folder* at = &top;
        std::u16string_view rest = f.path;
        for (std::size_t cut; (cut = rest.find(u'\\')) != rest.npos; rest.remove_prefix(cut + 1))
            at = &at->folders[std::u16string(rest.substr(0, cut))];
        at->files.emplace_back(rest, f);
    }
    Tree t(root);
    std::vector<std::pair<NodeId, const Folder*>> queue{{0, &top}};
    while (!queue.empty()) {
        const auto [id, folder] = queue.back();
        queue.pop_back();
        std::vector<Entry> entries;
        for (const auto& [name, sub] : folder->folders) entries.push_back({.name = name, .directory = true});
        for (const auto& [name, f] : folder->files)
            entries.push_back({.name = name, .size = f.size, .mtime = kNow - f.years * kYear - 1000});
        NodeId child = t.add_children(id, entries);
        for (const auto& [name, sub] : folder->folders) queue.push_back({child++, &sub});
    }
    t.finish();
    return t;
}

NodeId find(const Tree& t, const std::u16string& path) {
    for (NodeId i = 0; i < t.size(); ++i)
        if (t.path(i) == path) return i;
    return kNoNode;
}

const Junk* junk(const Overview& o, JunkKind kind) {
    for (const Junk& j : o.junk)
        if (j.kind == kind) return &j;
    return nullptr;
}

std::string kinds(const Tree& t, const Overview& o) {
    std::string out;
    for (const Junk& j : o.junk)
        for (const NodeId id : j.best) out += std::string(junk_title(j.kind)) + ": " + utf8(t.path(id)) + "\n";
    return out;
}

void windows() {
    const std::u16string me = u"Users\\Я\\", local = me + u"AppData\\Local\\";
    const Tree t = make(u"C:\\", {
        {u"$Recycle.Bin\\S-1\\старое.mkv", 900 * kMb, 9},
        {u"Windows\\Temp\\a.log", 5 * kMb},
        {u"Windows\\System32\\big.dll", 70 * kMb, 6},
        {u"Windows\\SoftwareDistribution\\Download\\x\\y.cab", 300 * kMb},
        {u"Windows.old\\Windows\\z.dll", 200 * kMb, 3},
        {local + u"Temp\\глубже\\b.tmp", 40 * kMb},
        {local + u"CrashDumps\\app.dmp", 30 * kMb},
        {local + u"Google\\Chrome\\User Data\\Default\\Cache\\Cache_Data\\f1", 60 * kMb},
        {local + u"Google\\Chrome\\User Data\\Default\\Bookmarks", 2 * kMb},
        {local + u"Программа\\Cache\\c1", 10 * kMb},
        {local + u"Программа\\resources\\app\\node_modules\\m.js", 11 * kMb},
        {local + u"npm-cache\\p", 12 * kMb},
        {me + u"Downloads\\Setup.EXE", 80 * kMb, 2},
        {me + u"Downloads\\фильм.mkv", 700 * kMb, 3},
        {me + u"Downloads\\фильм 2.mkv.crdownload", 90 * kMb},
        {me + u"Documents\\Cache\\важное.docx", 3 * kMb, 7},
        {me + u"Documents\\Setup.exe", 4 * kMb},
        {me + u"Downloads\\Executables\\tool.msi", 6 * kMb},
        {me + u"Downloads\\Программа\\app.exe", 6 * kMb},
        {u"ProgramData\\NVIDIA Corporation\\NVIDIA app\\UpdateFramework\\ota-artifacts\\d.exe", 50 * kMb},
        {u"ProgramData\\Ubisoft\\Ubisoft Game Launcher\\patch\\p", 45 * kMb},
        {me + u"AppData\\Roaming\\Vortex\\downloads\\игра\\мод.zip", 35 * kMb},
        {u"Проект\\patch\\p", 9 * kMb},
        {local + u"Rockstar Games\\Игра\\CrashLogs\\l", 20 * kMb},
        {local + u"NuGet\\v3-cache\\n", 10 * kMb},
        {me + u"code\\site\\node_modules\\lib\\node_modules\\x.js", 25 * kMb},
        {u"Games\\steamapps\\common\\Игра\\data.bin", 5000 * kMb, 8},
        {u"Games\\steamapps\\shadercache\\1\\s", 15 * kMb},
    });
    const std::vector<std::u16string> protect{u"c:\\windows", u"C:\\Program Files"};
    const auto system = find_folders(t, protect);
    check(system == std::vector<NodeId>{find(t, u"C:\\Windows")}, "system folders are found in any case");
    const Overview o = make_overview(t, 0, system, kNow, 50);
    std::printf("%s", kinds(t, o).c_str());

    const auto only = [&](JunkKind kind, std::vector<std::u16string> paths) {
        const Junk* j = junk(o, kind);
        std::vector<NodeId> want;
        for (const auto& p : paths) want.push_back(find(t, p));
        return j && j->best == want && j->places == want.size();
    };
    const std::u16string c = u"C:\\";
    check(only(JunkKind::Bin, {u"C:\\$Recycle.Bin"}), "recycle bin");
    check(only(JunkKind::Temp, {c + local + u"Temp", u"C:\\Windows\\Temp"}), "temp folders, biggest first, counted whole");
    check(only(JunkKind::Updates, {u"C:\\Windows\\SoftwareDistribution\\Download", u"C:\\Windows.old"}), "windows updates");
    check(only(JunkKind::Browser, {c + local + u"Google\\Chrome\\User Data\\Default\\Cache"}), "browser cache, not bookmarks");
    check(only(JunkKind::Apps, {c + local + u"Программа\\Cache"}), "cache of a program");
    check(only(JunkKind::Packages, {c + me + u"code\\site\\node_modules", c + local + u"npm-cache", c + local + u"NuGet\\v3-cache"}),
          "packages: a nested folder is not counted twice, modules of an installed program are not junk");
    check(only(JunkKind::Installers, {c + me + u"Downloads\\Setup.EXE", c + me + u"Downloads\\Executables\\tool.msi"}),
          "installers only in Downloads, not programs unpacked there");
    check(only(JunkKind::Leftovers, {c + me + u"Downloads\\фильм 2.mkv.crdownload"}), "unfinished downloads");
    check(only(JunkKind::Dumps, {c + local + u"CrashDumps", c + local + u"Rockstar Games\\Игра\\CrashLogs"}), "crash dumps and logs of games");
    check(only(JunkKind::Launchers, {u"C:\\ProgramData\\NVIDIA Corporation\\NVIDIA app\\UpdateFramework\\ota-artifacts",
                                     u"C:\\ProgramData\\Ubisoft\\Ubisoft Game Launcher\\patch", c + me + u"AppData\\Roaming\\Vortex\\downloads"}),
          "driver, launcher and mod downloads; an ordinary folder named patch is left alone");
    check(only(JunkKind::Graphics, {u"C:\\Games\\steamapps\\shadercache"}), "shader cache");
    check(std::is_sorted(o.junk.begin(), o.junk.end(), [](const Junk& a, const Junk& b) { return a.bytes > b.bytes; }),
          "biggest kind comes first");
    check(kinds(t, o).find("Documents") == std::string::npos, "a user's own folder named Cache is left alone");

    // Старое: без корзины, Windows и игр.
    check(o.old[0].best == std::vector<NodeId>{find(t, c + me + u"Downloads\\фильм.mkv"), find(t, u"C:\\Windows.old\\Windows\\z.dll"),
                                               find(t, c + me + u"Downloads\\Setup.EXE"), find(t, c + me + u"Documents\\Cache\\важное.docx")},
          "old files, biggest first");
    check(o.old[1].files == 4 && o.old[2].files == 1 && o.old[2].bytes == 3 * kMb, "two and five years");

    std::uint64_t files = 0, bytes = 0;
    for (const Found& f : o.types) files += f.files, bytes += f.bytes;
    check(files == t[0].file_count && bytes == t[0].size, "types add up to the whole disk");
    check(o.types[std::size_t(FileType::Video)].bytes == 1600 * kMb, "video in the bin takes space too");

    const NodeId inside = find(t, c + local + u"Temp\\глубже");
    const Overview deep = make_overview(t, inside, system, kNow, 50);
    check(deep.junk.size() == 1 && deep.junk[0].kind == JunkKind::Temp && deep.junk[0].best == std::vector<NodeId>{inside},
          "a folder inside Temp is temporary as a whole");
    const Overview win = make_overview(t, find(t, u"C:\\Windows\\System32"), system, kNow, 50);
    check(win.old[0].files == 0 && win.types[std::size_t(FileType::Other)].files == 1, "inside Windows nothing is offered as old");
    check(make_overview(t, 0, system, kNow, 1).types[std::size_t(FileType::Other)].best.size() == 1, "lists are cut, not counts");
}

void roots() {
    const Tree t = make(u"C:\\Windows\\System32", {{u"a.dll"}});
    const std::vector<std::u16string> protect{u"C:\\Windows"};
    check(find_folders(t, protect) == std::vector<NodeId>{0}, "the chosen folder itself lies in Windows");
    const Tree temp = make(u"C:\\Users\\Me\\AppData\\Local\\Temp", {{u"x\\a"}});
    const Overview o = make_overview(temp, 0, {}, kNow, 9);
    check(o.junk.size() == 1 && o.junk[0].best == std::vector<NodeId>{0}, "the chosen folder itself is Temp");
    const Tree nix = make(u"/", {{u"tmp\\a"}, {u"home\\me\\.cache\\mozilla\\b"}, {u"home\\me\\.cache\\thumbnails\\c"}, {u"home\\me\\tmp\\d"}});
    const Overview l = make_overview(nix, 0, {}, kNow, 9);
    check(junk(l, JunkKind::Temp) && junk(l, JunkKind::Temp)->places == 1 && junk(l, JunkKind::Browser) && junk(l, JunkKind::Apps),
          "places of Linux");
}

} // namespace

int main() {
    windows();
    roots();
    const Tree big = make_demo_tree(1000000, kNow);
    const auto from = std::chrono::steady_clock::now();
    const Overview o = make_overview(big, 0, {}, kNow, 60);
    std::printf("обзор миллиона файлов: %.0f мс\n",
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count());
    std::uint64_t files = 0;
    for (const Found& f : o.types) files += f.files;
    check(files <= big[0].file_count && files > 900000, "a million files are counted");
    return failures;
}
