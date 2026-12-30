#include <diskcity/text.hpp>

#include <cstdio>
#include <ctime>
#include <vector>

namespace diskcity {

std::string utf8(std::u16string_view s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        char32_t c = s[i];
        const bool pair = c >= 0xd800 && c < 0xdc00 && i + 1 < s.size() && s[i + 1] >= 0xdc00 && s[i + 1] < 0xe000;
        if (pair) c = 0x10000 + ((c - 0xd800) << 10) + (s[++i] - 0xdc00u);
        else if (c >= 0xd800 && c < 0xe000) c = 0xfffd; // непарный суррогат
        if (c < 0x80) out += char(c);
        else if (c < 0x800) out += {char(0xc0 | (c >> 6)), char(0x80 | (c & 63))};
        else if (c < 0x10000) out += {char(0xe0 | (c >> 12)), char(0x80 | ((c >> 6) & 63)), char(0x80 | (c & 63))};
        else out += {char(0xf0 | (c >> 18)), char(0x80 | ((c >> 12) & 63)), char(0x80 | ((c >> 6) & 63)), char(0x80 | (c & 63))};
    }
    return out;
}

std::u16string utf16(std::string_view s) {
    std::u16string out;
    for (std::size_t i = 0; i < s.size();) {
        const auto lead = static_cast<unsigned char>(s[i++]);
        const int more = lead < 0x80 ? 0 : lead >= 0xc2 && lead < 0xe0 ? 1
                         : lead >= 0xe0 && lead < 0xf0 ? 2 : lead >= 0xf0 && lead < 0xf5 ? 3 : -1;
        char32_t c = more <= 0 ? lead : lead & (0x3f >> more);
        int got = 0;
        while (got < more && i < s.size() && (static_cast<unsigned char>(s[i]) & 0xc0) == 0x80)
            c = c << 6 | (static_cast<unsigned char>(s[i++]) & 0x3f), ++got;
        if (more < 0 || got < more || c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) c = 0xfffd;
        if (c < 0x10000) out += char16_t(c);
        else out += {char16_t(0xd800 + ((c - 0x10000) >> 10)), char16_t(0xdc00 + ((c - 0x10000) & 0x3ff))};
    }
    return out;
}

char16_t fold_case(char16_t c) {
    if (c < 0x80) return c >= u'A' && c <= u'Z' ? char16_t(c + 32) : c;
    if ((c >= 0xc0 && c <= 0xde && c != 0xd7) || (c >= 0x391 && c <= 0x3a9) || (c >= 0x410 && c <= 0x42f))
        return char16_t(c + 32);
    if (c >= 0x400 && c <= 0x40f) return char16_t(c + 80);
    // Дальше заглавная и строчная стоят парами.
    if ((c >= 0x100 && c <= 0x12f) || (c >= 0x14a && c <= 0x177) || (c >= 0x460 && c <= 0x481) ||
        (c >= 0x48a && c <= 0x4bf) || (c >= 0x4d0 && c <= 0x52f))
        return char16_t(c | 1);
    if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17e)) return char16_t(c + (c & 1));
    return c;
}

char16_t fold_name(char16_t c) {
    c = fold_case(c);
    return c == u'ё' ? u'е' : c;
}

std::string human(std::uint64_t bytes) {
    const char* units[] = {"Б", "КБ", "МБ", "ГБ", "ТБ"};
    double v = double(bytes);
    int u = 0;
    while (v >= 1024 && u < 4) v /= 1024, ++u;
    char buf[32];
    std::snprintf(buf, sizeof buf, u ? "%.1f %s" : "%.0f %s", v, units[u]);
    for (char& c : buf)
        if (c == '.') c = ','; // по-русски дробная часть через запятую
    return buf;
}

std::string grouped(std::uint64_t n) {
    std::string out = std::to_string(n);
    for (std::size_t i = out.size(); i > 3;) out.insert(i -= 3, "\u00a0");
    return out;
}

namespace {
std::string formatted(std::int64_t unix_seconds, const char* format) {
    const std::time_t when = std::time_t(unix_seconds);
    char buf[32] = "";
    if (const std::tm* parts = unix_seconds > 0 ? std::localtime(&when) : nullptr)
        std::strftime(buf, sizeof buf, format, parts);
    return buf;
}
} // namespace

std::string date(std::int64_t unix_seconds) { return formatted(unix_seconds, "%d.%m.%Y"); }
std::string moment(std::int64_t unix_seconds) { return formatted(unix_seconds, "%d.%m %H:%M"); }

std::string wrapped_path(std::u16string_view path, std::size_t columns, std::size_t max_lines) {
    std::vector<std::u16string_view> lines;
    while (!path.empty()) {
        // Иероглифы и эмодзи вдвое шире букв.
        std::size_t used = 0, end = 0, soft = 0;
        while (end < path.size()) {
            const char16_t c = path[end];
            const bool second_half = c >= 0xdc00 && c < 0xe000; // её ширина учтена в первой
            used += second_half ? 0 : c >= 0x1100 ? 2 : 1;
            if (used > columns && end > 0) break;
            ++end;
            if (path[end - 1] == u'\\' || path[end - 1] == u'/' || path[end - 1] == u' ') soft = end;
        }
        if (end < path.size() && soft > 0) end = soft;
        lines.push_back(path.substr(0, end));
        path.remove_prefix(end);
    }
    std::string out;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (max_lines && lines.size() > max_lines && i == max_lines / 2) {
            out += "\n…";
            i = lines.size() - (max_lines - max_lines / 2 - 1);
        }
        if (i > 0) out += '\n';
        out += utf8(lines[i]);
    }
    return out;
}

namespace {
std::string counted(std::uint64_t n, const char* one, const char* few, const char* many) {
    const auto tens = n % 100, ones = n % 10;
    const char* word = tens >= 11 && tens <= 14 ? many : ones == 1 ? one : ones >= 2 && ones <= 4 ? few : many;
    return grouped(n) + " " + word;
}
} // namespace

std::string files_count(std::uint64_t n) { return counted(n, "файл", "файла", "файлов"); }
std::string folders_count(std::uint64_t n) { return counted(n, "папка", "папки", "папок"); }

} // namespace diskcity
