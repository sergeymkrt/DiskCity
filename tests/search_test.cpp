// Поиск по имени, список самых больших файлов и подписи.
#include "../app/demo.hpp"
#include "check.hpp"

#include <diskcity/search.hpp>
#include <diskcity/text.hpp>

#include <algorithm>
#include <chrono>

using namespace diskcity;

// Условия в запросе: размер, дата, вид и маска.
void filters() {
    constexpr std::int64_t kNow = 1800000000, kDay = 86400;
    constexpr std::uint64_t kMB = 1 << 20;
    Tree t(u"C:\\Тест");
    const Entry in[] = {{.name = u"Отпуск", .directory = true},
                        {.name = u"старый фильм.mkv", .size = 3000 * kMB, .mtime = kNow - 800 * kDay},
                        {.name = u"новый фильм.MP4", .size = 2000 * kMB, .mtime = kNow - 2 * kDay},
                        {.name = u"clip.mp4", .size = 5 * kMB, .mtime = kNow - 400 * kDay},
                        {.name = u"backup.zip", .size = 1500 * kMB, .mtime = kNow - 500 * kDay},
                        {.name = u"без даты.zip", .size = 1100 * kMB}};
    const NodeId a = t.add_children(0, in);
    const Entry deep[] = {{.name = u"clip2.mp4", .size = 1200 * kMB, .mtime = kNow - 20 * kDay}};
    const NodeId d = t.add_children(a, deep);
    t.finish();
    const auto look = [&](std::u16string_view q) { return find(t, parse_query(q, kNow), 10).best; };
    using L = std::vector<NodeId>;

    check(look(u"тип:видео > 1 ГБ старше года") == L{a + 1}, "big old videos");
    check(look(u">1гб") == look(u"больше 1 ГБ") && look(u">1гб") == look(u"> 1024") && look(u">1гб") == look(u">=1gb") &&
              look(u">1гб") == L{a + 1, a + 2, a + 4, d, a + 5}, "ways to write a size");
    check(look(u"<10 мб") == L{a + 3} && look(u"> 1,4 ГБ < 1.5гб") == L{a + 4}, "size between two edges");
    check(look(u"новее недели") == L{a + 2} && look(u"новее 1 месяца") == L{a + 2, d}, "fresh files, never folders");
    check(look(u"старше 2 лет") == L{a + 1}, "a file without a date is not old");
    check(look(u"*.mp4") == L{a + 2, d, a + 3} && look(u"*.zip;*.MKV") == L{a + 1, a + 4, a + 5}, "masks");
    check(look(u"clip?.*") == L{d} && look(u"clip*") == L{d, a + 3}, "mask fits the whole name");
    check(look(u"отпуск > 1 ГБ") == L{a} && look(u"отпуск > 2 ГБ").empty(), "folders by name and size");
    check(look(u"фильм >") == look(u"фильм") && look(u"фильм > ") == look(u"фильм"), "unfinished size is ignored");
    check(look(u"старше").empty() && look(u"старый") == L{a + 1}, "other words stay words");
    check(!matches_mask(u"abc", u"a?") && matches_mask(u"abcabd", u"*ab?") && matches_mask(u"", u"*") && !matches_mask(u"", u"?"),
          "mask rules");
    check(matches_mask(std::u16string(30000, u'a'), u"*a*a*a*b") == false, "no explosion on bad masks");

    check(with_filter(u"фильм >1 ГБ  старше года", Filter::Size, u"> 10 ГБ") == u"фильм старше года > 10 ГБ", "filter is replaced");
    check(with_filter(u"> 1 ГБ", Filter::Size, u"").empty(), "filter is removed");
    check(with_filter(u"", Filter::Type, u"тип:видео") == u"тип:видео", "filter is added");
    check(parse_query(u"тип:видео кот > 1  ГБ", kNow).text_of(Filter::Size) == u"> 1 ГБ", "text of a filter");
    check(parse_query(u" > ", kNow).empty() && parse_query(u"тип:", kNow).empty(), "nothing to search yet");
}

int main() {
    Tree t(u"C:\\Тест");
    const Entry top[] = {{.name = u"Фильмы", .directory = true},
                         {.name = u"Ёлка 2024.MP4", .size = 500},
                         {.name = u"readme.txt", .size = 10},
                         {.name = u"пустой фильм.txt"}};
    const NodeId a = t.add_children(0, top);
    const Entry in[] = {{.name = u"Мой Фильм (2024).mkv", .size = 900}, {.name = u"ФИЛЬМ.avi", .size = 700},
                        {.name = u"Ещё", .directory = true}};
    const NodeId b = t.add_children(a, in);
    const Entry deep[] = {{.name = u"фильм 3.mkv", .size = 100}};
    const NodeId c = t.add_children(b + 2, deep);
    t.finish();

    Found f = find_by_name(t, u"фильм", 10);
    check(f.files == 4 && f.folders == 1 && f.bytes == 1700, "search counts files and folders");
    check(f.best == std::vector<NodeId>{a, b, b + 1, c, a + 3}, "biggest matches come first");
    f = find_by_name(t, u"  2024 фИл ", 10);
    check(f.best == std::vector<NodeId>{b}, "every word must match, in any order and case");
    check(find_by_name(t, u"елка", 5).files == 1 && find_by_name(t, u"ЕЩЕ", 5).folders == 1, "ё and е are the same");
    check(find_by_name(t, u".mp4", 5).files == 1, "search by extension");
    f = find_by_name(t, u"фильм", 2);
    check(f.files == 4 && f.best == std::vector<NodeId>{a, b}, "limit cuts the list, not the count");
    check(find_by_name(t, u" ", 5).best.empty() && find_by_name(t, u"", 5).files == 0, "empty query finds nothing");
    check(find_by_name(t, u"Тест", 5).files + find_by_name(t, u"Тест", 5).folders == 0, "path of the root is not a name");

    check(t.largest_files(2) == std::vector<NodeId>{b, b + 1}, "largest files of the disk");
    check(t.largest_files(9, b + 2) == std::vector<NodeId>{c}, "largest files of a folder");
    check(t.inside(c, a) && t.inside(c, 0) && t.inside(a, a) && !t.inside(a + 1, a) && !t.inside(a, c), "what lies where");
    t.remove_file(b);
    check(t.largest_files(1) == std::vector<NodeId>{b + 1} && find_by_name(t, u"мой", 5).files == 0,
          "removed file is not found");

    filters();

    const Tree big = make_demo_tree(1000000, 1800000000);
    const auto ms = [](auto from) {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    };
    auto from = std::chrono::steady_clock::now();
    const Found many = find_by_name(big, u"файл 1", 50);
    std::printf("поиск по миллиону имён: %.0f мс, нашлось %llu\n", ms(from), (unsigned long long)many.files);
    from = std::chrono::steady_clock::now();
    const auto best = big.largest_files(20);
    std::printf("20 самых больших: %.1f мс\n", ms(from));
    std::vector<std::uint64_t> sizes;
    for (NodeId i = 0; i < big.size(); ++i)
        if (!big[i].directory) sizes.push_back(big[i].size);
    std::partial_sort(sizes.begin(), sizes.begin() + 20, sizes.end(), std::greater<>());
    bool same = best.size() == 20;
    for (std::size_t i = 0; same && i < 20; ++i) same = big[best[i]].size == sizes[i];
    check(same, "20 largest of a million are right");
    std::vector<bool> marks;
    const auto few = find(big, parse_query(u"файл", 0), 5, nullptr, &marks);
    check(few.best.size() == 5 && std::uint64_t(std::count(marks.begin(), marks.end(), true)) == few.files + few.folders,
          "everything found is marked, not only the largest");
    const std::atomic<bool> stop{true};
    check(find_by_name(big, u"файл", 50, &stop).files < 5000, "search stops when asked");

    check(utf16("Файл 🎬") == u"Файл 🎬" && utf8(utf16("abc")) == "abc", "utf-8 to utf-16");
    check(utf16("\xff" "a\xd0") == u"\ufffda\ufffd", "broken utf-8 is survived");
    check(wrapped_path(std::u16string(5000, u'x'), 50, 0).size() == 5000 + 99, "whole path on demand");
    check(folders_count(21) == "21 папка" && folders_count(5) == "5 папок", "folder plural forms");
    return failures;
}
