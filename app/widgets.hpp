// Общие детали панелей: подпись, карточка, кнопка.
#pragma once

#include <bamboo/bamboo.hpp>

#include <functional>
#include <string>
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

// Слой на всё окно, который ставит карточку по центру.
inline bamboo::Element centered(bamboo::Element&& content) {
    bamboo::Element layer = bamboo::div();
    layer.absolute().top(0).left(0).size_full().flex().items_center().justify_center();
    layer.child(std::move(content));
    return layer;
}

} // namespace diskcity::widgets
