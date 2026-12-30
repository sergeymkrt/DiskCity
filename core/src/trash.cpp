#include <diskcity/trash.hpp>

#include <diskcity/text.hpp>

namespace diskcity {
namespace {

bool same_name(std::u16string_view a, std::u16string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (fold_case(a[i]) != fold_case(b[i])) return false;
    return true;
}

std::u16string_view without_slash(std::u16string_view path) {
    while (!path.empty() && path.back() == u'\\') path.remove_suffix(1);
    return path;
}

} // namespace

bool is_inside(std::u16string_view path, std::u16string_view folder) {
    folder = without_slash(folder);
    if (folder.empty() || path.size() < folder.size()) return false;
    return same_name(path.substr(0, folder.size()), folder) &&
           (path.size() == folder.size() || path[folder.size()] == u'\\');
}

TrashRefusal check_place(std::u16string_view file, const ProtectedPlaces& places) {
    // Папка корзины лежит в корне каждого диска.
    const auto first = file.find(u'\\');
    if (first != file.npos && is_inside(file.substr(first + 1), u"$Recycle.Bin"))
        return TrashRefusal::InRecycleBin;
    for (const auto& folder : places.folders)
        if (is_inside(file, folder)) return TrashRefusal::SystemFolder;
    const auto parent = file.substr(0, file.rfind(u'\\') == file.npos ? 0 : file.rfind(u'\\'));
    if (same_name(parent, without_slash(places.system_drive))) return TrashRefusal::SystemRoot;
    return TrashRefusal::None;
}

TrashRefusal check_bin(std::uint64_t size, std::uint64_t used, std::uint64_t capacity) {
    if (size >= capacity) return TrashRefusal::TooBig;
    return used >= capacity || size > capacity - used ? TrashRefusal::BinFull : TrashRefusal::None;
}

std::uint64_t default_bin_capacity(std::uint64_t volume_size) {
    // 10% от первых 40 ГБ и 5% от остального.
    constexpr std::uint64_t kFirst = 40ull << 30;
    return volume_size <= kFirst ? volume_size / 10 : kFirst / 10 + (volume_size - kFirst) / 20;
}

std::string refusal_text(const TrashCheck& c) {
    switch (c.refusal) {
    case TrashRefusal::None: return {};
    case TrashRefusal::NotFound:
        return "Файла уже нет на этом месте. Нажмите «Обновить», чтобы просканировать папку заново.";
    case TrashRefusal::Changed:
        return "Файл изменился, пока окно было открыто. Проверьте его и попробуйте ещё раз.";
    case TrashRefusal::NotAFile: return "Это папка, а программа удаляет только отдельные файлы.";
    case TrashRefusal::Link: return "Это ссылка на другой файл, а не сам файл.";
    case TrashRefusal::CloudOnly:
        return "Файл есть только в облаке и не занимает место на этом диске.";
    case TrashRefusal::SystemFolder:
        return "Файл лежит в системной папке. В Windows, Program Files и ProgramData удаление "
               "заблокировано: программы и сама система могут перестать работать. Ненужную "
               "программу удаляйте через «Параметры» Windows.";
    case TrashRefusal::SystemRoot:
        return "Файл лежит в корне системного диска. Там удаление заблокировано: среди таких файлов "
               "есть нужные самой Windows.";
    case TrashRefusal::InRecycleBin:
        return "Файл уже в корзине. Чтобы освободить место, очистите корзину.";
    case TrashRefusal::NetworkDrive:
        return "Это сетевой диск, у него нет корзины. Файл стёрся бы навсегда.";
    case TrashRefusal::RemovableDrive:
        return "У съёмных дисков нет корзины. Файл стёрся бы навсегда.";
    case TrashRefusal::BinDisabled:
        return "Корзина для этого диска выключена. Файл стёрся бы навсегда. Включить её можно в "
               "свойствах корзины.";
    case TrashRefusal::TooBig:
        return "Файл не помещается в корзину: он занимает " + human(c.size) + ", а вся корзина этого "
               "диска " + human(c.bin_capacity) + ". Файл стёрся бы навсегда. Увеличить корзину можно "
               "в её свойствах.";
    case TrashRefusal::BinFull:
        return "В корзине мало места: занято " + human(c.bin_used) + " из " + human(c.bin_capacity) +
               ". Чтобы принять файл, Windows навсегда стёрла бы из неё старые. Очистите корзину и "
               "попробуйте снова.";
    case TrashRefusal::BadName:
        return "У файла необычное имя, и Windows может принять его за другой файл.";
    case TrashRefusal::PathTooLong:
        return "Путь к файлу слишком длинный: корзина Windows такие не принимает. Файл стёрся бы "
               "навсегда.";
    case TrashRefusal::Denied: return "Нет прав на удаление этого файла.";
    case TrashRefusal::Busy:
        return "Файл открыт в другой программе. Закройте её и попробуйте снова.";
    case TrashRefusal::Unsupported: return "Удаление в корзину пока работает только в Windows.";
    case TrashRefusal::Failed: break;
    }
    return "Windows не смогла переместить файл в корзину. Файл остался на месте.";
}

} // namespace diskcity
