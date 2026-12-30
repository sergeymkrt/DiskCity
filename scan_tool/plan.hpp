// План города одной страницей HTML: районы, здания и подсказки под мышью.
#pragma once
#include <diskcity/layout.hpp>
#include <diskcity/text.hpp>

#include <filesystem>
#include <string>

bool write_plan(const std::filesystem::path& file, const diskcity::Tree& tree, const diskcity::City& city);
