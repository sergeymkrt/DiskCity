// Корзина Windows. Каждый вызов может надолго задуматься, поэтому только из
// фонового потока. Права администратора никогда не запрашиваются.
#pragma once

#include <diskcity/trash.hpp>

namespace diskcity {

// Можно ли удалить файл. Ничего не меняет и не открывает содержимое.
TrashCheck check_trash(const std::u16string& path);
// Перемещает в корзину ровно тот файл, который проверил check_trash. Сначала
// проверяет всё заново, а потом убеждается, что файл действительно в корзине.
TrashResult move_to_trash(const TrashCheck& check);

// Windows, Program Files, ProgramData: там удаление заблокировано.
std::vector<std::u16string> system_folders();

// Открывает Проводник и выделяет в нём файл или папку.
bool show_in_explorer(const std::u16string& path);
bool open_recycle_bin();

} // namespace diskcity
