// Мелочи, зависящие от системы.
#pragma once
#include <string>

namespace diskcity::platform {
void init_process();                     // журнал и выбор видеокарты
void show_error(const std::string& text);
bool secondary_button_down();            // правая или средняя кнопка мыши зажата
} // namespace diskcity::platform
