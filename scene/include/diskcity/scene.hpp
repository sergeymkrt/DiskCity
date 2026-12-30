// Граница между приложением и рендером города. Приложение знает только этот
// файл: чтобы заменить рендер, достаточно заново реализовать эти функции.
// Все вызовы идут из потока интерфейса.
#pragma once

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

// Одно здание, 32 байта. Совпадает со struct Box в шейдере.
struct Box {
    float x = 0, z = 0;          // центр основания
    float width = 1, depth = 1;  // по x и по z
    float height = 1, base = 0;  // высота и отметка основания
    std::uint32_t color = 0xffffffff; // 0xAABBGGRR
    std::uint32_t reserved = 0;
};
static_assert(sizeof(Box) == 32);

// Здания загружаются в видеопамять один раз, при следующем кадре.
DISKCITY_SCENE_API void set_boxes(std::vector<Box> boxes);
DISKCITY_SCENE_API void set_camera(const Camera& camera);

struct Stats {
    std::uint64_t frames = 0;  // сколько раз сцена реально нарисована
    std::uint64_t uploads = 0; // сколько раз здания отправлены в видеопамять
    std::uint32_t boxes = 0;
    std::uint32_t pixel_width = 0, pixel_height = 0;
};
DISKCITY_SCENE_API Stats stats();

// Имя модуля, под которым рендер подключается к BambouI NativeSurface.
DISKCITY_SCENE_API const char* module_name();

} // namespace diskcity::scene
