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

std::string date(std::int64_t unix_seconds) {
    const std::time_t when = std::time_t(unix_seconds);
    char buf[32] = "";
    if (const std::tm* parts = unix_seconds > 0 ? std::localtime(&when) : nullptr)
        std::strftime(buf, sizeof buf, "%d.%m.%Y", parts);
    return buf;
}

std::string wrapped_path(std::u16string_view path, std::size_t columns) {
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
        if (lines.size() > 8 && i == 4) {
            out += "\n…";
            i = lines.size() - 3;
        }
        if (i > 0) out += '\n';
        out += utf8(lines[i]);
    }
    return out;
}

std::string files_count(std::uint64_t n) {
    const auto tens = n % 100, ones = n % 10;
    const char* word = tens >= 11 && tens <= 14 ? "файлов"
                       : ones == 1              ? "файл"
                       : ones >= 2 && ones <= 4 ? "файла"
                                                : "файлов";
    return grouped(n) + " " + word;
}

} // namespace diskcity
