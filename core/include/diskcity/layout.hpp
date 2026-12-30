// Раскладка города: squarified treemap по дереву папок.
//
// Объём здания точно пропорционален размеру файла. Площадь участка растёт как
// размер в степени 2/3, высота добирает остальное, поэтому здания похожи на
// кубы: огромный файл заметен, но не занимает собой весь город.
//
// Раскладка считается по размерам на момент сканирования. После удаления файла
// его участок пустеет, а остальные здания остаются ровно на своих местах.
#pragma once

#include <diskcity/tree.hpp>

namespace diskcity {

struct LayoutOptions {
    std::size_t max_buildings = 100000;
    double city_side = 1000;    // сторона города, центр в начале координат
    double height_scale = 1;    // 1: здание на обычном участке это куб
    double min_share = 1e-9;    // файлы мельче этой доли города всегда объединяются
};

struct District {
    NodeId node = kNoNode;
    std::uint32_t parent = 0; // индекс района; у корня указывает на себя
    std::uint32_t level = 0;
    float x0 = 0, z0 = 0, x1 = 0, z1 = 0;
};

struct Building {
    NodeId node = kNoNode;      // файл или, если group, папка с мелкими файлами
    std::uint32_t district = 0;
    std::uint32_t file_count = 1; // для подписи «ещё N файлов»
    FileType type = FileType::Other;
    bool group = false;
    std::uint64_t size = 0;
    std::int64_t mtime = 0;
    float x = 0, z = 0;         // центр основания
    float width = 0, depth = 0, height = 0;
};

struct City {
    std::vector<District> districts; // родитель всегда раньше вложенных
    std::vector<Building> buildings;
    std::uint64_t group_below = 0;   // файлы меньше этого размера объединены
    double volume_per_byte = 0;
};

// root это весь диск или район, в который вошёл человек.
City build_city(const Tree& tree, NodeId root, const LayoutOptions& options = {});

} // namespace diskcity
