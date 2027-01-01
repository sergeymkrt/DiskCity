#include <diskcity/update.hpp>

#include <algorithm>
#include <charconv>

namespace diskcity {
namespace {

// Строки «имя=значение». Незнакомые пропускаются, чтобы формат мог расти.
template <class F>
void each_pair(std::string_view text, F use) {
    while (!text.empty()) {
        const std::size_t end = std::min(text.find('\n'), text.size());
        std::string_view row = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        if (row.ends_with('\r')) row.remove_suffix(1);
        if (const std::size_t eq = row.find('='); eq != std::string_view::npos)
            use(row.substr(0, eq), row.substr(eq + 1));
    }
}

template <class N>
bool whole_number(std::string_view s, N& out) {
    const auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), out);
    return !s.empty() && error == std::errc{} && end == s.data() + s.size();
}

} // namespace

std::optional<Version> parse_version(std::string_view text) {
    Version v{};
    for (std::size_t i = 0; i < v.size(); ++i) {
        const bool last = i + 1 == v.size();
        const std::size_t dot = last ? text.size() : text.find('.');
        if (dot == std::string_view::npos || !whole_number(text.substr(0, dot), v[i])) return std::nullopt;
        text.remove_prefix(last ? dot : dot + 1);
    }
    return v;
}

bool newer(std::string_view candidate, std::string_view current) {
    const auto a = parse_version(candidate), b = parse_version(current);
    return a && b && *a > *b;
}

std::optional<UpdateInfo> parse_update(std::string_view text) {
    constexpr std::uint64_t kMaxSetup = 500ull << 20;
    UpdateInfo u;
    bool size_ok = false;
    each_pair(text, [&](std::string_view name, std::string_view value) {
        if (name == "version") u.version = value;
        else if (name == "sha256") u.sha256 = value;
        else if (name == "size") size_ok = whole_number(value, u.size);
    });
    const bool hash_ok = u.sha256.size() == 64 && std::all_of(u.sha256.begin(), u.sha256.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
    if (!parse_version(u.version) || !hash_ok || !size_ok || u.size == 0 || u.size > kMaxSetup) return std::nullopt;
    return u;
}

Settings parse_settings(std::string_view text) {
    Settings s;
    each_pair(text, [&](std::string_view name, std::string_view value) {
        if (name == "auto_update") s.auto_update = value != "0";
        else if (name == "explorer_menu") s.explorer_menu = value != "0";
        else if (name == "skip" && !value.empty()) s.skip.emplace_back(value);
        else if (name == "recent" && !value.empty() && s.recent.size() < kRecentPlaces) s.recent.emplace_back(value);
        else if (name == "colors") s.colors = value == "1" ? 1 : value == "2" ? 2 : 0;
        else if (name == "highlight") s.highlight = value != "0";
        else if (name == "labels") s.labels = value != "0";
        else if (name == "tried" && parse_version(value)) s.tried = value;
    });
    return s;
}

std::string format_settings(const Settings& s) {
    std::string out = std::string("auto_update=") + (s.auto_update ? "1" : "0") + "\nexplorer_menu=" + (s.explorer_menu ? "1" : "0") +
                      "\ntried=" + s.tried + "\ncolors=" + std::to_string(s.colors) + "\nhighlight=" + (s.highlight ? "1" : "0") +
                      "\nlabels=" + (s.labels ? "1" : "0") + "\n";
    const auto add = [&](const char* name, const std::vector<std::string>& paths) {
        for (const std::string& path : paths)
            if (path.find_first_of("\r\n") == path.npos) out += name + path + "\n"; // в Linux имя может быть и таким
    };
    add("skip=", s.skip);
    add("recent=", s.recent);
    return out;
}

void remember_place(Settings& s, const std::string& path) {
    std::erase(s.recent, path);
    s.recent.insert(s.recent.begin(), path);
    if (s.recent.size() > kRecentPlaces) s.recent.resize(kRecentPlaces);
}

} // namespace diskcity
