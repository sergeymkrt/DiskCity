// Граница между приложением и рендером города. Приложение знает только этот
// файл: чтобы заменить рендер, достаточно заново реализовать эти функции.
// Все вызовы идут из потока интерфейса.
#pragma once

#include <diskcity/box.hpp>
#include <diskcity/camera.hpp>

#include <cstdint>
#include <vector>

#if defined(_WIN32)
#  if defined(DISKCITY_SCENE_BUILD)
#    define DISKCITY_SCENE_API __declspec(dllexport)
#  else
#    define DISKCITY_SCENE_API __declspec(dllimport)
#  endif
#else
#  define DISKCITY_SCENE_API __attribute__((visibility("default")))
#endif

namespace diskcity::scene {

// Коробки загружаются в видеопамять один раз, при следующем кадре. Что из них
// видно, рендер решает сам по районам.
DISKCITY_SCENE_API void set_city(std::vector<Box> boxes, std::vector<Cluster> clusters);
DISKCITY_SCENE_API void set_camera(const Camera& camera);
// Подсвеченные коробки: под курсором и выбранная. kNoBox, если таких нет.
DISKCITY_SCENE_API void set_marks(std::uint32_t hovered, std::uint32_t selected);

struct Stats {
    std::uint64_t frames = 0;  // сколько раз сцена реально нарисована
    std::uint64_t uploads = 0; // сколько раз город отправлен в видеопамять
    std::uint32_t boxes = 0;   // нарисовано в последнем кадре
    std::uint32_t pixel_width = 0, pixel_height = 0;
};
DISKCITY_SCENE_API Stats stats();

// Имя модуля, под которым рендер подключается к BambouI NativeSurface.
DISKCITY_SCENE_API const char* module_name();

} // namespace diskcity::scene
