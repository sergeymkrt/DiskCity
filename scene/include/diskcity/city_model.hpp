// Город из раскладки: коробки для рендера и обратная связь «коробка - файл».
#pragma once

#include <diskcity/layout.hpp>
#include <diskcity/pick.hpp>

namespace diskcity {

struct CityModel {
    static constexpr std::uint32_t kNone = 0xffffffffu;

    City city;
    std::vector<Box> boxes;           // плиты и здания, в конце блоки для дальних районов
    std::vector<Cluster> clusters;    // нулевой это весь город
    std::vector<std::uint32_t> building_box; // по номеру здания
    std::vector<std::uint32_t> district_box; // по номеру района: его плита
    PickIndex pick;

    // Номер здания или района в city по коробке; kNone, если это не оно.
    [[nodiscard]] std::uint32_t building_of(std::uint32_t box) const;
    [[nodiscard]] std::uint32_t district_of(std::uint32_t box) const;

private:
    friend CityModel make_city_model(City city, std::int64_t now);
    std::vector<std::uint32_t> owner_; // старший бит: район
};

// now: текущее время в секундах с 1970 года. Свежие файлы ярче, старые тусклее.
CityModel make_city_model(City city, std::int64_t now);

// 0xRRGGBB, для подписей в окне.
std::uint32_t type_color(FileType type);
const char* type_name(FileType type);      // «архивы», для списка цветов
const char* type_of_file(FileType type);   // «архив», для одного файла

// Камера, при которой объект виден целиком.
Camera frame_box(const Camera& now, const Box& box);
Camera frame_district(const Camera& now, const District& d);

} // namespace diskcity
