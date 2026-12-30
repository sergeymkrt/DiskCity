// План города одной страницей HTML: районы, здания и подсказки под мышью.
#pragma once
#include <diskcity/layout.hpp>

#include <filesystem>
#include <string>

std::string utf8(std::u16string_view s);
std::string human(std::uint64_t bytes);
bool write_plan(const std::filesystem::path& file, const diskcity::Tree& tree, const diskcity::City& city);
