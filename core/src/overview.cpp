#include <diskcity/overview.hpp>

#include <diskcity/text.hpp>

#include <algorithm>
#include <initializer_list>
#include <optional>
#include <string_view>

namespace diskcity {
namespace {

using Parts = std::vector<std::u16string>; // путь по частям, строчными буквами
using View = std::u16string_view;

constexpr std::uint64_t kSmallLeftover = 1 << 20; // мельче не показываем

std::u16string folded(View s) {
    std::u16string out(s);
    for (char16_t& c : out) c = fold_case(c);
    return out;
}

Parts split(View path) {
    Parts out;
    while (!path.empty()) {
        const auto cut = std::min(path.find_first_of(u"\\/"), path.size());
        if (cut > 0) out.push_back(folded(path.substr(0, cut)));
        path.remove_prefix(std::min(cut + 1, path.size()));
    }
    return out;
}

bool one_of(View s, std::initializer_list<View> list) {
    return std::find(list.begin(), list.end(), s) != list.end();
}

// Путь кончается этими папками.
bool tail(std::span<const std::u16string> path, std::initializer_list<View> last) {
    return path.size() >= last.size() &&
           std::equal(last.begin(), last.end(), path.end() - std::ptrdiff_t(last.size()));
}
bool passes(std::span<const std::u16string> path, std::initializer_list<View> names) {
    return std::any_of(path.begin(), path.end(), [&](const auto& p) { return one_of(p, names); });
}

bool is_browser(std::span<const std::u16string> path) {
    return passes(path, {u"chrome", u"google-chrome", u"chromium", u"edge", u"microsoft-edge", u"firefox", u"mozilla",
                         u"brave-browser", u"bravesoftware", u"yandexbrowser", u"yandex-browser", u"opera software",
                         u"opera", u"vivaldi"});
}

// Только хорошо известные места: лучше пропустить чей-то кэш, чем назвать мусором
// нужную папку. path: путь папки целиком.
std::optional<JunkKind> kind_of_folder(std::span<const std::u16string> path, bool linux_paths, bool system) {
    if (path.empty()) return std::nullopt;
    const View name = path.back();
    if (linux_paths) {
        if ((path.size() == 1 && name == u"tmp") || (path.size() == 2 && tail(path, {u"var", u"tmp"}))) return JunkKind::Temp;
        if (tail(path, {u".local", u"share", u"trash"})) return JunkKind::Bin;
        if (path.size() >= 2 && path[path.size() - 2] == u".cache") {
            if (one_of(name, {u"pip", u"yarn", u"go-build", u"uv", u"ccache"})) return JunkKind::Packages;
            return is_browser(path.last(1)) ? JunkKind::Browser : JunkKind::Apps;
        }
    } else {
        if (path.size() == 2) { // прямо в корне диска
            if (name == u"$recycle.bin") return JunkKind::Bin;
            if (one_of(name, {u"windows.old", u"$windows.~bt", u"$windows.~ws"})) return JunkKind::Updates;
        }
        if (path.size() == 3 && tail(path, {u"windows", u"temp"})) return JunkKind::Temp;
        if (tail(path, {u"appdata", u"local", u"temp"}) || tail(path, {u"microsoft", u"windows", u"inetcache"})) return JunkKind::Temp;
        if (tail(path, {u"windows", u"softwaredistribution", u"download"})) return JunkKind::Updates;
        if (tail(path, {u"appdata", u"local", u"crashdumps"}) || tail(path, {u"windows", u"minidump"}) ||
            tail(path, {u"windows", u"livekernelreports"}) || tail(path, {u"programdata", u"microsoft", u"windows", u"wer"}))
            return JunkKind::Dumps;
        if (tail(path, {u"appdata", u"local", u"d3dscache"}) || tail(path, {u"nvidia", u"dxcache"}) ||
            tail(path, {u"nvidia", u"glcache"}) || tail(path, {u"amd", u"dxcache"}) || tail(path, {u"amd", u"dxccache"}) ||
            tail(path, {u"appdata", u"local", u"star citizen"}))
            return JunkKind::Graphics;
        if ((name == u"ota-artifacts" && passes(path, {u"nvidia corporation"})) ||
            (name == u"patch" && passes(path, {u"ubisoft game launcher"})) ||
            tail(path, {u"appdata", u"roaming", u"vortex", u"downloads"}))
            return JunkKind::Launchers;
        if (passes(path, {u"appdata"})) {
            if (one_of(name, {u"crashlogs", u"crashdumps", u"crashreports", u"crash reports"})) return JunkKind::Dumps;
            if (tail(path, {u"nuget", u"v3-cache"}) || tail(path, {u"nuget", u"http-cache"})) return JunkKind::Packages;
            if (name == u"npm-cache" || tail(path, {u"pip", u"cache"}) || tail(path, {u"yarn", u"cache"})) return JunkKind::Packages;
            if (one_of(name, {u"cache", u"cache2", u"code cache", u"gpucache", u"cacheddata", u"cachestorage"}))
                return is_browser(path) ? JunkKind::Browser : JunkKind::Apps;
        }
    }
    if (tail(path, {u"steamapps", u"shadercache"})) return JunkKind::Graphics;
    if (system) return std::nullopt;
    if (tail(path, {u".gradle", u"caches"}) || tail(path, {u".nuget", u"packages"}) || tail(path, {u".m2", u"repository"}) ||
        tail(path, {u".cargo", u"registry"}) || tail(path, {u".npm", u"_cacache"}))
        return JunkKind::Packages;
    // node_modules внутри готовой программы это её часть, а не пакеты проекта.
    if (name == u"node_modules" && !passes(path, {u"appdata", u"resources", u"program files", u"program files (x86)", u"lib"}))
        return JunkKind::Packages;
    return std::nullopt;
}

std::optional<JunkKind> kind_of_file(const Node& n, View name, std::span<const std::u16string> folder) {
    const auto dot = name.rfind(u'.');
    if (n.size < kSmallLeftover || dot == name.npos || name.size() - dot > 12) return std::nullopt;
    const std::u16string ext = folded(name.substr(dot + 1));
    if (one_of(ext, {u"tmp", u"crdownload", u"part", u"partial", u"opdownload"})) return JunkKind::Leftovers;
    if (one_of(ext, {u"dmp", u"mdmp"})) return JunkKind::Dumps;
    // Установщики часто раскладывают по подпапке Executables.
    if (!folder.empty() && folder.back() == u"executables") folder = folder.first(folder.size() - 1);
    if (!folder.empty() && one_of(folder.back(), {u"downloads", u"загрузки"}) &&
        one_of(ext, {u"exe", u"msi", u"msix", u"iso", u"deb", u"rpm", u"appimage"}))
        return JunkKind::Installers;
    return std::nullopt;
}

// Самые большие из добавленных. Куча, наверху самый маленький.
class Best {
public:
    Best(const Tree& tree, std::vector<NodeId>& out, std::size_t limit) : tree_(tree), out_(out), limit_(limit) {}
    void add(NodeId id) {
        const auto cmp = [this](NodeId a, NodeId b) { return bigger(a, b); };
        if (out_.size() == limit_) {
            if (limit_ == 0 || !bigger(id, out_.front())) return;
            std::pop_heap(out_.begin(), out_.end(), cmp);
            out_.pop_back();
        }
        out_.push_back(id);
        std::push_heap(out_.begin(), out_.end(), cmp);
    }
    void finish() {
        std::sort_heap(out_.begin(), out_.end(), [this](NodeId a, NodeId b) { return bigger(a, b); });
    }

private:
    bool bigger(NodeId a, NodeId b) const {
        return tree_[a].size != tree_[b].size ? tree_[a].size > tree_[b].size : a < b;
    }
    const Tree& tree_;
    std::vector<NodeId>& out_;
    std::size_t limit_;
};

} // namespace

std::vector<NodeId> find_folders(const Tree& tree, std::span<const std::u16string> paths) {
    std::vector<NodeId> out;
    const Parts root = split(tree.name(tree.root()));
    for (const auto& path : paths) {
        const Parts want = split(path);
        if (want.empty()) continue;
        const std::size_t common = std::min(want.size(), root.size());
        if (!std::equal(want.begin(), want.begin() + std::ptrdiff_t(common), root.begin())) continue;
        if (want.size() <= root.size()) return {tree.root()}; // всё дерево внутри такой папки
        NodeId at = tree.root();
        for (std::size_t i = root.size(); i < want.size() && at != kNoNode; ++i) {
            const Node& dir = tree[at];
            at = kNoNode;
            for (std::uint32_t k = 0; k < dir.child_count && at == kNoNode; ++k)
                if (const NodeId id = dir.first_child + k; tree[id].directory && folded(tree.name(id)) == want[i]) at = id;
        }
        if (at != kNoNode) out.push_back(at);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

Overview make_overview(const Tree& tree, NodeId folder, std::span<const NodeId> system,
                       std::int64_t now, std::size_t limit) {
    Overview out;
    std::vector<Best> types, old;
    for (Found& f : out.types) types.emplace_back(tree, f.best, limit);
    for (Found& f : out.old) old.emplace_back(tree, f.best, limit);
    std::array<Junk, std::size_t(JunkKind::Dumps) + 1> junk;
    const auto add_junk = [&](JunkKind kind, NodeId id) {
        Junk& j = junk[std::size_t(kind)];
        if (tree[id].size == 0) return;
        ++j.places;
        j.bytes += tree[id].size;
        Best(tree, j.best, limit).add(id);
    };
    const auto is_system = [&](NodeId id) { return std::find(system.begin(), system.end(), id) != system.end(); };

    struct Step {
        NodeId node;
        std::uint32_t depth; // сколько частей пути у родителя
        bool system, junk;
    };
    const bool linux_paths = tree.name(tree.root()).starts_with(u'/');
    Parts parts = split(tree.path(folder));
    Step first{folder, 0, false, false};
    for (NodeId i = folder; i != kNoNode; i = tree[i].parent) first.system |= is_system(i);
    // Могли войти внутрь кэша: тогда вся эта папка и есть кэш.
    for (std::size_t n = 1; n <= parts.size() && !first.junk; ++n)
        if (const auto kind = kind_of_folder(std::span(parts).first(n), linux_paths, first.system)) {
            add_junk(*kind, folder);
            first.junk = true;
        }
    first.depth = std::uint32_t(parts.size());

    std::vector<Step> steps{first};
    while (!steps.empty()) {
        const Step at = steps.back();
        steps.pop_back();
        const Node& dir = tree[at.node];
        if (at.node != folder) {
            parts.resize(at.depth);
            parts.push_back(folded(tree.name(at.node)));
        }
        Step next{0, at.node == folder ? at.depth : at.depth + 1, at.system, at.junk};
        if (at.node != folder && !at.junk)
            if (const auto kind = kind_of_folder(parts, linux_paths, at.system)) {
                add_junk(*kind, at.node);
                next.junk = true;
            }
        // Удалённое раньше в старых файлах не показываем: оно уже в корзине.
        const bool hidden = !parts.empty() && one_of(parts.back(), {u"$recycle.bin", u"system volume information"});
        next.system |= hidden;
        for (std::uint32_t k = 0; k < dir.child_count; ++k) {
            const NodeId id = dir.first_child + k;
            const Node& n = tree[id];
            if (n.removed || n.size == 0) continue;
            if (n.directory) {
                steps.push_back({id, next.depth, next.system || is_system(id), next.junk});
                continue;
            }
            const auto count = [&](Found& f, Best& best) {
                ++f.files;
                f.bytes += n.size;
                best.add(id);
            };
            count(out.types[std::size_t(n.type)], types[std::size_t(n.type)]);
            if (!next.system && n.type != FileType::Game && n.mtime > 0)
                for (std::size_t y = 0; y < kOldYears.size(); ++y)
                    if (n.mtime < now - std::int64_t(kOldYears[y]) * 31556952) count(out.old[y], old[y]);
            if (!next.system && !next.junk)
                if (const auto kind = kind_of_file(n, tree.name(id), parts)) add_junk(*kind, id);
        }
    }
    for (Best& b : types) b.finish();
    for (Best& b : old) b.finish();
    for (std::size_t k = 0; k < junk.size(); ++k) {
        if (junk[k].places == 0) continue;
        junk[k].kind = JunkKind(k);
        out.junk.push_back(std::move(junk[k]));
        Best(tree, out.junk.back().best, limit).finish();
    }
    std::stable_sort(out.junk.begin(), out.junk.end(), [](const Junk& a, const Junk& b) { return a.bytes > b.bytes; });
    return out;
}

const char* junk_title(JunkKind kind) {
    switch (kind) {
    case JunkKind::Bin: return "Корзина";
    case JunkKind::Temp: return "Временные папки";
    case JunkKind::Updates: return "Остатки обновлений Windows";
    case JunkKind::Browser: return "Кэш браузеров";
    case JunkKind::Apps: return "Кэш программ";
    case JunkKind::Graphics: return "Кэш видеокарты и игр";
    case JunkKind::Packages: return "Пакеты для разработки";
    case JunkKind::Launchers: return "Загрузки драйверов, лаунчеров и модов";
    case JunkKind::Installers: return "Установщики в «Загрузках»";
    case JunkKind::Leftovers: return "Временные и недокачанные файлы";
    case JunkKind::Dumps: return "Отчёты о сбоях";
    }
    return "";
}

std::string junk_advice(JunkKind kind, bool linux_paths) {
    switch (kind) {
    case JunkKind::Bin: return "Место освободится, когда вы очистите корзину.";
    case JunkKind::Temp:
        return linux_paths ? "Обычно система чистит их сама. Файлы открытых программ не трогайте."
                           : "Чистить через «Параметры» Windows: «Система», «Память», «Временные файлы».";
    case JunkKind::Updates:
        return "Чистить через «Параметры» Windows: «Система», «Память», «Временные файлы». После этого нельзя вернуться "
               "к прошлой версии Windows.";
    case JunkKind::Browser: return "Чистить в настройках браузера. Сайты потом скачают его заново.";
    case JunkKind::Apps: return "Чистить в настройках самой программы, когда она закрыта. Там могут быть и файлы, скачанные для работы без сети.";
    case JunkKind::Graphics: return "Создаётся заново сам. После очистки игры первое время могут подтормаживать.";
    case JunkKind::Packages: return "Скачаются заново при следующей сборке проекта.";
    case JunkKind::Launchers:
        return "Остаются после обновлений NVIDIA и Ubisoft и установки модов через Vortex. Сначала закройте эти программы. Без "
               "архива мод придётся скачать заново, чтобы переустановить.";
    case JunkKind::Installers: return "Если программа уже установлена, её установщик обычно не нужен.";
    case JunkKind::Leftovers: return "Сначала проверьте, что загрузка не идёт прямо сейчас.";
    case JunkKind::Dumps: return "Нужны только тому, кто разбирается в причине сбоя.";
    }
    return {};
}

} // namespace diskcity
