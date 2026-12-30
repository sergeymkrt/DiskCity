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

inline constexpr std::uint32_t kBright = 0xF1F4FF, kText = 0xCFD8F6, kDim = 0x94A2CC, kWarn = 0xFFC061, kGood = 0x8FF0B8;
// Голографические цвета рамок, кнопок и полос; тёмный для букв поверх них.
inline constexpr std::uint32_t kCyan = 0x8FE9FF, kViolet = 0xC3A6FF, kPink = 0xFF9ADE, kInk = 0x0C0F22;
inline constexpr std::uint32_t kGlass = 0x0B0E24;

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

// Жирнее обычного. Шрифт лежит в папке assets; без неё буквы останутся обычными.
inline bamboo::Element strong(const std::string& s, float size, std::uint32_t color) {
    bamboo::Element e = label(s, size, color);
    e.font_family("Inter").font_weight(bamboo::FontWeight::SemiBold);
    return e;
}

// Крупный заголовок и большие числа.
inline bamboo::Element title(const std::string& s, float size, std::uint32_t color = kBright) {
    bamboo::Element e = label(s, size, color);
    e.font_family("Unbounded").font_weight(bamboo::FontWeight::SemiBold);
    return e;
}

inline bamboo::Element icon(const char* svg, float size, std::uint32_t color) {
    bamboo::Element e = bamboo::div();
    e.w(bamboo::px(size)).h(bamboo::px(size)).shrink(0).icon_svg(svg).icon_tint(bamboo::rgb(color));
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

// Меняет вид элемента, пока на нём курсор.
template <class Change>
bamboo::Element& on_hover(bamboo::Element& e, Change change) {
    bamboo::Style s = e.style();
    change(s);
    e.hover_style(s);
    return e;
}

// Тёмное стекло с радужной кромкой. Без vibrancy(): поверх города BambouI
// оставляет под размытием резкую картинку.
inline bamboo::Element& glass(bamboo::Element& e, float radius) {
    e.rounded(radius).bg_gradient(bamboo::rgba(0x161A40, 232), bamboo::rgba(kGlass, 238), 90);
    e.border(1, bamboo::rgba(kCyan, 60));
    e.border_gradient(bamboo::rgba(kCyan, 150), bamboo::rgba(kViolet, 70), bamboo::rgba(kPink, 120), 30);
    return e;
}

inline bamboo::Element card() {
    bamboo::Element c = bamboo::div();
    c.flex_col().gap(10).px(16).py(14);
    glass(c, 18);
    c.ignore_drag(); // иначе сдвиг города перехватит нажатия на кнопки
    c.on_hover_move([](float, float) {}); // без этого наведение проходит сквозь карточку в город
    return c;
}

enum class Look { Quiet, Main, Danger };

// Кнопка со значком. Без подписи получается квадратной.
inline bamboo::Element button(const char* svg, const std::string& name, Look look, std::function<void()> action) {
    bamboo::Element box = bamboo::div();
    box.flex().items_center().justify_center().gap(7).h(bamboo::px(34)).shrink(0).rounded(11);
    if (name.empty()) box.w(bamboo::px(34));
    else box.px(13);
    std::uint32_t ink = kInk;
    if (look == Look::Main) {
        box.bg_gradient(bamboo::rgb(kCyan), bamboo::rgb(kViolet), 20);
        on_hover(box, [](bamboo::Style& s) {
            s.gradient.from = bamboo::rgb(0xC4F5FF);
            s.gradient.to = bamboo::rgb(kPink);
        });
    } else if (look == Look::Danger) {
        box.bg_gradient(bamboo::rgb(0xFF9AC0), bamboo::rgb(0xFF6A8E), 20);
        on_hover(box, [](bamboo::Style& s) {
            s.gradient.from = bamboo::rgb(0xFFBDD6);
            s.gradient.to = bamboo::rgb(0xFF86A4);
        });
    } else {
        ink = kText;
        box.bg(bamboo::rgba(0xA9B8FF, 26)).border(1, bamboo::rgba(0xA9B8FF, 36));
        on_hover(box, [](bamboo::Style& s) {
            s.bg = bamboo::rgba(0xA9B8FF, 58);
            s.border_color = bamboo::rgba(kCyan, 150);
        });
    }
    box.cursor(bamboo::Cursor::Hand).on_click(std::move(action));
    if (svg) box.child(icon(svg, 16, look == Look::Quiet ? kCyan : ink));
    if (!name.empty()) box.child(strong(name, 13, ink));
    return box;
}

// Кнопка из одного значка, без фона: закрыть, свернуть.
inline bamboo::Element small_button(const char* svg, std::function<void()> action) {
    bamboo::Element box = bamboo::div();
    box.flex().items_center().justify_center().w(bamboo::px(28)).h(bamboo::px(28)).shrink(0).rounded(9);
    on_hover(box, [](bamboo::Style& s) { s.bg = bamboo::rgba(0xA9B8FF, 50); });
    box.cursor(bamboo::Cursor::Hand).on_click(std::move(action));
    box.child(icon(svg, 16, kDim));
    return box;
}

// Переключатель: один из нескольких рядом стоящих. Обёртка для них: segments().
inline bamboo::Element segment(const std::string& name, bool on, std::function<void()> action) {
    bamboo::Element box = bamboo::div();
    box.flex().items_center().justify_center().grow(1).h(bamboo::px(28)).rounded(9);
    if (on) box.bg_gradient(bamboo::rgb(kCyan), bamboo::rgb(kViolet), 20);
    else on_hover(box, [](bamboo::Style& s) { s.bg = bamboo::rgba(0xA9B8FF, 40); });
    box.cursor(bamboo::Cursor::Hand).on_click(std::move(action));
    box.child(on ? strong(name, 12.5f, kInk) : label(name, 12.5f, kText));
    return box;
}
inline bamboo::Element segments(float width) {
    bamboo::Element row = bamboo::div();
    row.flex().items_center().gap(2).p(3).w(bamboo::px(width)).rounded(12);
    row.bg(bamboo::rgba(0x04061A, 150)).border(1, bamboo::rgba(0xA9B8FF, 26));
    return row;
}

// Значок на цветной плашке.
inline bamboo::Element badge(const char* svg, float size, std::uint32_t color) {
    bamboo::Element box = bamboo::div();
    box.flex().items_center().justify_center().w(bamboo::px(size)).h(bamboo::px(size)).shrink(0).rounded(size * 0.3f);
    box.bg(bamboo::rgba(color, 40)).border(1, bamboo::rgba(color, 90));
    box.child(icon(svg, size * 0.54f, color));
    return box;
}

// Полоса: какая часть занята или готова.
inline bamboo::Element meter(float width, float height, float share, bamboo::Color from, bamboo::Color to) {
    bamboo::Element track = bamboo::div(), fill = bamboo::div();
    track.w(bamboo::px(width)).h(bamboo::px(height)).rounded(height / 2).bg(bamboo::rgba(0xA9B8FF, 34));
    fill.w(bamboo::px(std::clamp(width * share, height, width))).h(bamboo::px(height)).rounded(height / 2);
    fill.bg_gradient(from, to);
    track.child(fill);
    return track;
}
inline bamboo::Element meter(float width, float share) {
    return meter(width, 6, share, bamboo::rgb(kCyan), bamboo::rgb(kPink));
}

// Строка настроек с переключателем.
inline bamboo::Element switch_row(const std::string& name, bool on, float width, std::function<void()> action) {
    bamboo::Element row = strip(12), slider = bamboo::div(), knob = bamboo::div(), gap = bamboo::div();
    slider.flex().items_center().w(bamboo::px(42)).h(bamboo::px(24)).px(3).rounded(12);
    if (on) slider.justify_end().bg_gradient(bamboo::rgb(kCyan), bamboo::rgb(kViolet), 20);
    else slider.bg(bamboo::rgba(0xA9B8FF, 60));
    slider.child(knob.w(bamboo::px(18)).h(bamboo::px(18)).rounded(9).bg(bamboo::rgb(on ? kInk : kText)));
    row.w(bamboo::px(width)).px(14).py(12).rounded(13).bg(bamboo::rgba(0xA9B8FF, 18)).border(1, bamboo::rgba(0xA9B8FF, 30));
    on_hover(row, [](bamboo::Style& s) { s.bg = bamboo::rgba(0xA9B8FF, 40); });
    row.child(strong(name, 14, kBright)).child(gap.grow(1)).child(slider);
    row.cursor(bamboo::Cursor::Hand).on_click(std::move(action));
    return row;
}

// Клавиша в подсказке.
inline bamboo::Element keycap(const std::string& name) {
    bamboo::Element box = bamboo::div();
    box.flex().items_center().justify_center().px(7).h(bamboo::px(22)).rounded(6);
    box.bg(bamboo::rgba(0xA9B8FF, 30)).border(1, bamboo::rgba(0xA9B8FF, 60));
    box.child(strong(name, 12, kBright));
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
