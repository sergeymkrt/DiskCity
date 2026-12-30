// Таблица папок: порядок, раскрытые ветки, то, что не поместилось.
#include "check.hpp"

#include <diskcity/folders.hpp>

using namespace diskcity;

int main() {
    using Kind = FolderRow::Kind;
    Tree t(u"C:\\");
    const Entry top[] = {{.name = u"Папка 10", .directory = true}, {.name = u"папка 2", .directory = true},
                         {.name = u"Пустая", .directory = true},   {.name = u"a.bin", .size = 50},
                         {.name = u"b.bin", .size = 5}};
    const NodeId a = t.add_children(0, top);
    const Entry in[] = {{.name = u"x", .size = 100}, {.name = u"внутри", .directory = true}};
    const NodeId b = t.add_children(a, in);
    const Entry many[] = {{.name = u"1", .size = 1}, {.name = u"2", .size = 2}, {.name = u"3", .size = 3}};
    t.add_children(a + 1, many);
    const Entry deep[] = {{.name = u"y", .size = 20}};
    t.add_children(b + 1, deep);
    t.finish();

    auto rows = folder_rows(t, 0, {}, FolderSort::Size, 10);
    check(rows.size() == 3 && rows[0].node == a && rows[0].size == 120 && rows[0].files == 2 && rows[0].folders == 1, "biggest first");
    check(rows[1].kind == Kind::Files && rows[1].node == 0 && rows[1].size == 55 && rows[1].files == 2, "files of the folder itself");
    check(rows[2].node == a + 1 && rows[2].folders == 0, "empty folders are skipped");
    check(folder_rows(t, 0, {}, FolderSort::Files, 10)[0].node == a + 1, "by number of files");
    check(folder_rows(t, 0, {}, FolderSort::Name, 10)[0].node == a + 1, "2 goes before 10");

    rows = folder_rows(t, 0, {a, b + 1}, FolderSort::Size, 10);
    check(rows.size() == 6 && rows[1].kind == Kind::Files && rows[1].depth == 1 && rows[2].node == b + 1 && rows[2].depth == 1 &&
              rows[3].kind == Kind::Files && rows[3].depth == 2 && rows[4].depth == 0, "open folders show what is inside");
    rows = folder_rows(t, 0, {}, FolderSort::Size, 1);
    check(rows.size() == 2 && rows[1].kind == Kind::More && rows[1].folders == 1 && rows[1].size == 61 && rows[1].files == 5, "the rest in one row");
    t.remove_all(a);
    check(folder_rows(t, 0, {a}, FolderSort::Size, 10).size() == 2, "removed folder is gone");
    return failures ? 1 : 0;
}
