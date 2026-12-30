#include <diskcity/tree.hpp>

#include <algorithm>
#include <iterator>

namespace diskcity {
namespace {

struct Ext {
    std::u16string_view ext;
    FileType type;
};

using enum FileType;
// Отсортировано по расширению: поиск двоичный, порядок проверяет тест.
constexpr Ext kTypes[] = {
    {u"3gp", Video},   {u"7z", Archive},   {u"ai", Image},     {u"apk", Archive},
    {u"arw", Image},   {u"asm", Code},     {u"avi", Video},    {u"avif", Image},
    {u"bat", Code},    {u"bmp", Image},    {u"bsa", Game},     {u"bz2", Archive},
    {u"c", Code},      {u"cab", Archive},  {u"cc", Code},      {u"cmd", Code},
    {u"cpp", Code},    {u"cr2", Image},    {u"cs", Code},      {u"css", Code},
    {u"dart", Code},   {u"dds", Image},    {u"dng", Image},    {u"exr", Image},
    {u"flv", Video},   {u"gcf", Game},     {u"gif", Image},    {u"go", Code},
    {u"gz", Archive},  {u"h", Code},       {u"heic", Image},   {u"hpp", Code},
    {u"html", Code},   {u"ico", Image},    {u"ipynb", Code},   {u"iso", Archive},
    {u"jar", Archive}, {u"java", Code},    {u"jpeg", Image},   {u"jpg", Image},
    {u"js", Code},     {u"json", Code},    {u"jsx", Code},     {u"kt", Code},
    {u"lua", Code},    {u"m2ts", Video},   {u"m4v", Video},    {u"mkv", Video},
    {u"mov", Video},   {u"mp4", Video},    {u"mpeg", Video},   {u"mpg", Video},
    {u"msi", Archive}, {u"nef", Image},    {u"pak", Game},     {u"php", Code},
    {u"pk3", Game},    {u"png", Image},    {u"ps1", Code},     {u"psd", Image},
    {u"py", Code},     {u"rar", Archive},  {u"raw", Image},    {u"rb", Code},
    {u"rpf", Game},    {u"rs", Code},      {u"scss", Code},    {u"sh", Code},
    {u"sql", Code},    {u"svg", Image},    {u"swift", Code},   {u"tar", Archive},
    {u"tgz", Archive}, {u"tif", Image},    {u"tiff", Image},   {u"toml", Code},
    {u"tsx", Code},    {u"uasset", Game},  {u"ucas", Game},    {u"vob", Video},
    {u"vpk", Game},    {u"wad", Game},     {u"webm", Video},   {u"webp", Image},
    {u"wmv", Video},   {u"xml", Code},     {u"xz", Archive},   {u"yaml", Code},
    {u"yml", Code},    {u"zip", Archive},  {u"zst", Archive},
};
static_assert(std::is_sorted(std::begin(kTypes), std::end(kTypes),
                             [](const Ext& a, const Ext& b) { return a.ext < b.ext; }));

char16_t lower(char16_t c) { return c >= u'A' && c <= u'Z' ? char16_t(c + 32) : c; }

bool same(std::u16string_view a, std::u16string_view lowercase) {
    return std::equal(a.begin(), a.end(), lowercase.begin(), lowercase.end(),
                      [](char16_t x, char16_t y) { return lower(x) == y; });
}

} // namespace

FileType file_type_of(std::u16string_view name) {
    const auto dot = name.rfind(u'.');
    if (dot == name.npos || name.size() - dot - 1 > 6) return Other;
    char16_t buf[6];
    std::size_t n = 0;
    for (char16_t c : name.substr(dot + 1)) buf[n++] = lower(c);
    const std::u16string_view ext(buf, n);
    const auto it = std::lower_bound(std::begin(kTypes), std::end(kTypes), ext,
                                     [](const Ext& a, std::u16string_view b) { return a.ext < b; });
    return it != std::end(kTypes) && it->ext == ext ? it->type : Other;
}

bool is_game_folder(std::u16string_view parent, std::u16string_view name) {
    for (std::u16string_view f : {u"steamapps", u"epic games", u"gog games", u"riot games",
                                  u"xboxgames", u"ea games", u"rockstar games", u"battlestate games"})
        if (same(name, f)) return true;
    return (same(name, u"games") && same(parent, u"gog galaxy")) ||
           (same(name, u"games") && same(parent, u"ubisoft game launcher"));
}

} // namespace diskcity
