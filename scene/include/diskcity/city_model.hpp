// Город из раскладки: коробки для рендера и обратная связь «коробка - файл».
#pragma once

#include <diskcity/history.hpp>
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

    // Где в этом городе стоит файл или папка.
    struct Place {
        std::uint32_t box = kNoBox; // kNoBox: за пределами города
        bool own = false;           // false: внутри здания «ещё N файлов» или большего района
    };
    [[nodiscard]] Place locate(const Tree& tree, NodeId node) const;

private:
    friend CityModel make_city_model(City city, std::int64_t now);
    std::vector<std::uint32_t> owner_; // старший бит: район
    // Коробки по узлу дерева: у папки их может быть две, плита и «ещё N файлов».
    struct Spot { NodeId node; bool group; std::uint32_t box; };
    std::vector<Spot> spots_;          // по возрастанию (node, group)
    [[nodiscard]] std::uint32_t spot(NodeId node, bool group) const;
};

// now: текущее время в секундах с 1970 года. Свежие файлы ярче, старые тусклее.
CityModel make_city_model(City city, std::int64_t now);

// ---- Раскраска ----
struct Paint {
    std::uint32_t color = 0; // 0xRRGGBB
    float glow = 0;          // 0 тёмное заброшенное здание, 1 светится каждое окно
};
// По одному цвету на здание, в порядке city.buildings. Дальние районы получают средний.
void apply_paint(CityModel& m, const std::vector<Paint>& buildings);
std::vector<Paint> paint_by_type(const CityModel& m, std::int64_t now); // такой город сразу после постройки
std::vector<Paint> paint_by_age(const CityModel& m, std::int64_t now);
std::vector<Paint> paint_by_growth(const CityModel& m, const Tree& tree, const Growth& growth);
// marks: отмеченные файлы по номеру узла. Здание «ещё N файлов» тем ярче, чем больше их доля в нём.
std::vector<Paint> paint_marked(const CityModel& m, const Tree& tree, const std::vector<bool>& marks);

// До месяца, до года, до трёх лет, старше. -1: даты нет.
int age_group(std::int64_t mtime, std::int64_t now);
inline constexpr std::uint32_t kAgeColors[4] = {0x5fe3ff, 0x6f8cff, 0xc06bff, 0xff7a3d};
inline constexpr std::uint32_t kPlainColor = 0x5a6388, kGrewColor = 0xffb03a, kNewColor = 0xff5aa9, kShrankColor = 0x4fe39a;
inline constexpr std::uint32_t kFoundColor = 0x5ff2ff, kDimColor = 0x3c4464;

// 0xRRGGBB, для подписей в окне.
std::uint32_t type_color(FileType type);
const char* type_name(FileType type);      // «архивы», для списка цветов
const char* type_of_file(FileType type);   // «архив», для одного файла

// Камера, при которой объект виден целиком.
Camera frame_box(const Camera& now, const Box& box);
// height: высота самого высокого здания района.
Camera frame_district(const Camera& now, const District& d, float height = 0);
// Если объект box загорожен соседями, обходит его и смотрит с другой стороны или выше.
Camera clear_view(const CityModel& m, const Camera& goal, std::uint32_t box);
// Вход в район: он становится целым городом со стороной side. Камера пересчитана
// так, чтобы вид почти не изменился. leave_district делает обратное.
Camera enter_district(const Camera& now, const District& d, float side = 1000);
Camera leave_district(const Camera& now, const District& d, float side = 1000);

} // namespace diskcity
