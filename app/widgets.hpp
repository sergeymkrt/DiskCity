// Общие детали панелей: подпись, карточка, кнопка.
#pragma once

#include <diskcity/text.hpp>

#include <bamboo/bamboo.hpp>

#include <algorithm>
#include <functional>
#include <string>
#include <unordered_map>
#include <utility>

namespace diskcity::widgets {

inline constexpr std::uint32_t kBright = 0xEAF2FF, kText = 0xDDE6FF, kDim = 0x9FB0D8, kWarn = 0xFFB03A;

inline bamboo::Element label(const std::string& s, float size, std::uint32_t color) {
    bamboo::Element e = bamboo::text(s);
    e.text_size(size).text_color(bamboo::rgb(color)).text_selectable(false);
    return e;
}

inline bamboo::Element line(const std::string& s, float size, std::uint32_t color, float width) {
    bamboo::Element e = label(s, size, color);
    e.w(bamboo::px(width)).ellipsis();
    return e;
}

// ---- Текст по настоящей ширине букв ----
// Считать знаки мало: «W» втрое шире «i», и строка, которая не влезла, рвётся
// сама, а место под лишнюю строку никто не оставил.

inline float text_width(const std::string& s, float size) { return bamboo::measure_text_width(s, size); }

// Панели перестраиваются на каждое движение мыши, поэтому готовое запоминаем.
template <class Make>
std::string remembered(char kind, const std::string& text, float size, float width, Make make) {
    static std::unordered_map<std::string, std::string> seen;
    if (seen.size() > 2000) seen.clear();
    const std::string key = kind + std::to_string(size) + '/' + std::to_string(width) + '/' + text;
    const auto it = seen.find(key);
    return it != seen.end() ? it->second : seen.emplace(key, make()).first->second;
}

// Имя в одну строку. Прячется середина: начало и расширение остаются видны.
inline std::string short_name(const std::string& name, float size, float width) {
    if (name.size() < 300 && text_width(name, size) <= width) return name;
    return remembered('n', name, size, width, [&] {
        const std::u16string all = utf16(name);
        const auto cut = [&](std::size_t keep) {
            std::size_t head = keep - keep / 3, tail = all.size() - keep / 3;
            if (head > 0 && (all[head - 1] & 0xfc00) == 0xd800) --head; // эмодзи не рвём
            if (tail < all.size() && (all[tail] & 0xfc00) == 0xdc00) ++tail;
            return utf8(all.substr(0, head)) + "…" + utf8(all.substr(tail));
        };
        std::size_t low = 1, high = std::min<std::size_t>(all.size(), 300);
        while (low + 1 < high) {
            const std::size_t middle = (low + high) / 2;
            (text_width(cut(middle), size) <= width ? low : high) = middle;
        }
        return cut(low);
    });
}

// Папка в одну строку. Прячется начало: у соседних файлов оно одинаковое.
inline std::string path_tail(const std::string& path, float size, float width) {
    if (path.size() < 300 && text_width(path, size) <= width) return path;
    return remembered('t', path, size, width, [&] {
        for (std::size_t at = path.size() > 300 ? path.size() - 300 : 0; (at = path.find_first_of("\\/", at + 1)) != std::string::npos;)
            if (const std::string tail = "…" + path.substr(at); text_width(tail, size) <= width) return tail;
        const std::size_t last = path.find_last_of("\\/");
        return short_name(last == std::string::npos ? path : path.substr(last + 1), size, width);
    });
}

// Текст или путь в несколько строк, каждая из которых точно влезает в width.
inline std::string wrapped(const std::string& text, float size, float width, std::size_t max_lines = 0) {
    return remembered(char('0' + max_lines), text, size, width, [&] {
        const std::u16string all = utf16(text);
        std::size_t columns = std::size_t(width / (size * 0.45f));
        for (;; columns -= std::max<std::size_t>(1, columns / 20)) {
            const std::string out = wrapped_path(all, columns, max_lines);
            bool fits = true;
            for (std::size_t from = 0; fits && from < out.size();) {
                const std::size_t end = std::min(out.find('\n', from), out.size());
                fits = text_width(out.substr(from, end - from), size) <= width;
                from = end + 1;
            }
            if (fits || columns <= 4) return out;
        }
    });
}

inline bamboo::Element strip(float gap = 8) {
    bamboo::Element e = bamboo::div();
    e.flex().items_center().gap(gap);
    return e;
}

inline bamboo::Element card() {
    bamboo::Element c = bamboo::div();
    c.flex_col().gap(8).px(16).py(14).rounded(14);
    c.bg(bamboo::rgba(0x0A0F22, 214)).border(1.0f, bamboo::rgba(0x9FE8FF, 51));
    c.ignore_drag(); // иначе сдвиг города перехватит нажатия на кнопки
    c.on_hover_move([](float, float) {}); // без этого наведение проходит сквозь карточку в город
    return c;
}

enum class Look { Quiet, Main, Danger };

inline bamboo::Element button(const std::string& name, Look look, std::function<void()> action) {
    bamboo::Element box = bamboo::div();
    box.flex().items_center().px(12).py(7).rounded(9);
    box.bg(look == Look::Main     ? bamboo::rgb(0x9FE8FF)
           : look == Look::Danger ? bamboo::rgb(0xFF7A9A)
                                  : bamboo::rgba(0x9FE8FF, 34));
    box.cursor(bamboo::Cursor::Hand).on_click(std::move(action));
    box.child(label(name, 13, look == Look::Quiet ? kText : 0x0B0E1A));
    return box;
}

// Переключатель: один из нескольких рядом стоящих.
inline bamboo::Element chip(const std::string& name, bool on, std::function<void()> action) {
    bamboo::Element box = bamboo::div();
    box.flex().items_center().px(9).py(5).rounded(8).cursor(bamboo::Cursor::Hand).on_click(std::move(action));
    box.bg(on ? bamboo::rgb(0x9FE8FF) : bamboo::rgba(0x9FE8FF, 24));
    box.child(label(name, 13, on ? 0x0B0E1A : kText));
    return box;
}

// Слой на всё окно, который ставит карточку по центру.
inline bamboo::Element centered(bamboo::Element&& content) {
    bamboo::Element layer = bamboo::div();
    layer.absolute().top(0).left(0).size_full().flex().items_center().justify_center();
    layer.child(std::move(content));
    return layer;
}

} // namespace diskcity::widgets
