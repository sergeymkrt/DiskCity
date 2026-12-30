// Правила удаления: что нельзя трогать и что не поместится в корзину.
#include "check.hpp"

#include <diskcity/trash.hpp>

#include <set>

using namespace diskcity;
using R = TrashRefusal;

int main() {
    const ProtectedPlaces p{{u"C:\\Windows", u"C:\\Program Files", u"C:\\Program Files (x86)", u"C:\\ProgramData"},
                            u"C:\\"};
    check(check_place(u"C:\\Windows\\System32\\kernel32.dll", p) == R::SystemFolder, "Windows is protected");
    check(check_place(u"c:\\WINDOWS\\x", p) == R::SystemFolder, "letter case does not matter");
    check(check_place(u"C:\\Program Files (x86)\\Game\\data.pak", p) == R::SystemFolder &&
          check_place(u"C:\\Program Files\\a", p) == R::SystemFolder &&
          check_place(u"C:\\ProgramData\\a\\b", p) == R::SystemFolder, "programs are protected");
    check(check_place(u"C:\\pagefile.sys", p) == R::SystemRoot, "root of the system disk is protected");
    check(check_place(u"D:\\movie.mkv", p) == R::None, "root of another disk is fine");
    check(check_place(u"C:\\Windows.old\\a", p) == R::None && check_place(u"C:\\Program Files 2\\a", p) == R::None,
          "similar names are other folders");
    check(check_place(u"C:\\Users\\Я\\Windows\\a.txt", p) == R::None, "a folder named Windows elsewhere is fine");
    check(check_place(u"D:\\$RECYCLE.BIN\\S-1-5\\$R1.mkv", p) == R::InRecycleBin, "recycle bin itself");
    check(check_place(u"D:\\a\\$Recycle.Bin\\x", p) == R::None, "only the real bin counts");
    check(check_place(u"", p) == R::None && !is_inside(u"C:\\a", u""), "empty paths do not match");

    check(check_bin(100, 0, 1000) == R::None && check_bin(100, 900, 1000) == R::None, "fits");
    check(check_bin(100, 901, 1000) == R::BinFull && check_bin(1, 2000, 1000) == R::BinFull,
          "old files are never pushed out");
    check(check_bin(1000, 0, 1000) == R::TooBig && check_bin(5, 0, 0) == R::TooBig, "bigger than the whole bin");
    check(check_bin(~0ull, ~0ull, ~0ull) != R::None, "no overflow");
    check(default_bin_capacity(40ull << 30) == 4ull << 30 && default_bin_capacity(240ull << 30) == 14ull << 30,
          "default bin size");

    std::set<std::string> texts;
    TrashCheck c;
    for (int i = 0; i <= int(R::Failed); ++i) {
        c.refusal = R(i);
        texts.insert(refusal_text(c));
    }
    check(texts.size() == std::size_t(R::Failed) + 1, "every refusal has its own explanation");
    c.refusal = R::None;
    check(refusal_text(c).empty(), "nothing to explain when allowed");
    return failures;
}
