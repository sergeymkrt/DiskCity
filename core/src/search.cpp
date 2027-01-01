#include <diskcity/search.hpp>

#include <diskcity/text.hpp>

#include <algorithm>
#include <iterator>
#include <utility>

namespace diskcity {

namespace {

std::u16string folded(std::u16string_view s) {
    std::u16string out(s);
    for (char16_t& c : out) c = fold_name(c);
    return out;
}

std::vector<std::u16string> split(std::u16string_view s, std::u16string_view separators) {
    std::vector<std::u16string> out;
    while (true) {
        const auto from = s.find_first_not_of(separators);
        if (from == s.npos) return out;
        s.remove_prefix(from);
        const auto end = std::min(s.find_first_of(separators), s.size());
        out.emplace_back(s.substr(0, end));
        s.remove_prefix(end);
    }
}

// Число в начале строки, дробная часть через точку или запятую. Съедает его.
std::optional<double> take_number(std::u16string_view& s) {
    double value = 0, step = 1;
    std::size_t i = 0;
    bool digits = false, point = false;
    for (; i < s.size(); ++i) {
        if (s[i] >= u'0' && s[i] <= u'9') {
            digits = true;
            if (point) value += (s[i] - u'0') * (step /= 10);
            else value = value * 10 + (s[i] - u'0');
        } else if ((s[i] == u'.' || s[i] == u',') && digits && !point) {
            point = true;
        } else {
            break;
        }
    }
    if (!digits) return std::nullopt;
    s.remove_prefix(i);
    return value;
}

double size_unit(std::u16string_view s) {
    static constexpr std::u16string_view kUnits[][4] = {
        {u"б", u"b", u"байт", u"байта"}, {u"кб", u"kb", u"к", u"k"}, {u"мб", u"mb", u"м", u"m"},
        {u"гб", u"gb", u"г", u"g"},     {u"тб", u"tb", u"т", u"t"}};
    double value = 1;
    for (const auto& same : kUnits) {
        if (std::find(std::begin(same), std::end(same), s) != std::end(same)) return value;
        value *= 1024;
    }
    return 0;
}

double days_in(std::u16string_view s) {
    if (s == u"день" || s == u"дня" || s == u"дней") return 1;
    if (s.starts_with(u"недел")) return 7;
    if (s.starts_with(u"месяц")) return 30;
    if (s == u"год" || s == u"года" || s == u"лет") return 365;
    return 0;
}

std::optional<FileType> type_of(std::u16string_view s) {
    static constexpr std::pair<std::u16string_view, FileType> kTypes[] = {
        {u"видео", FileType::Video}, {u"игр", FileType::Game},  {u"архив", FileType::Archive},
        {u"код", FileType::Code},    {u"карт", FileType::Image}, {u"фото", FileType::Image},
        {u"изобр", FileType::Image}, {u"проч", FileType::Other}};
    for (const auto& [start, type] : kTypes)
        if (s.starts_with(start)) return type;
    return std::nullopt;
}

std::uint64_t to_bytes(double v) { return v >= 1e18 ? std::uint64_t(1e18) : std::uint64_t(v); }

} // namespace

bool Query::empty() const {
    return words.empty() && masks.empty() && min_size == 0 && max_size == UINT64_MAX &&
           changed_after == INT64_MIN && changed_before == INT64_MAX && !type;
}

std::u16string Query::text_of(Filter f) const {
    std::u16string out;
    for (const Part& p : parts)
        if (p.filter == f) out += (out.empty() ? u"" : u" ") + p.text;
    return out;
}

Query parse_query(std::u16string_view text, std::int64_t now) {
    Query q;
    const std::vector<std::u16string> raw = split(text, u" \t\u00a0");
    std::vector<std::u16string> low;
    for (const auto& r : raw) low.push_back(folded(r));
    for (std::size_t i = 0; i < raw.size();) {
        std::size_t used = 1;
        Filter filter = Filter::Name;
        const std::u16string& t = low[i];
        const auto next = [&](std::size_t n) { return i + n < low.size() ? std::u16string_view(low[i + n]) : std::u16string_view(); };

        const bool more = t[0] == u'>' || t == u"больше", less = t[0] == u'<' || t == u"меньше";
        const bool older = t == u"старше", newer = t == u"новее";
        if (more || less) {
            std::u16string_view rest = t[0] == u'>' || t[0] == u'<' ? std::u16string_view(t).substr(1) : std::u16string_view();
            if (rest.starts_with(u'=')) rest.remove_prefix(1);
            if (rest.empty()) rest = next(used), used += !rest.empty();
            if (const auto number = take_number(rest)) {
                double unit = rest.empty() ? 0 : size_unit(rest);
                if (rest.empty()) {
                    unit = size_unit(next(used));
                    if (unit > 0) ++used;
                    else unit = 1024 * 1024;
                }
                if (unit > 0) {
                    filter = Filter::Size;
                    const std::uint64_t bytes = to_bytes(*number * unit);
                    if (more) q.min_size = std::max(q.min_size, bytes);
                    else q.max_size = std::min(q.max_size, bytes);
                }
            }
            if (filter == Filter::Name) {
                used = 1;
                // «>» в именах не бывает: условие просто ещё не дописали.
                if (t[0] == u'>' || t[0] == u'<') filter = Filter::Size;
            }
        } else if (older || newer) {
            std::u16string_view rest = next(1);
            const auto number = take_number(rest);
            std::size_t words = 2;
            if (number && rest.empty()) rest = next(2), words = 3;
            if (const double days = days_in(rest) * number.value_or(1); days > 0) {
                const std::int64_t edge = now - std::int64_t(std::min(days, 1e6) * 86400);
                if (older) q.changed_before = std::min(q.changed_before, edge);
                else q.changed_after = std::max(q.changed_after, edge);
                filter = Filter::Age;
                used = words;
            }
        } else if (t.starts_with(u"тип:")) {
            filter = Filter::Type;
            std::u16string_view name = std::u16string_view(t).substr(4);
            if (name.empty()) name = next(1), used += !name.empty();
            if (const auto type = type_of(name)) q.type = type;
            else used = 1;
        }
        std::u16string whole = raw[i];
        for (std::size_t k = 1; k < used; ++k) whole += u" " + raw[i + k];
        if (filter == Filter::Name) {
            if (t.find_first_of(u"*?") != t.npos) q.masks.push_back(split(t, u";"));
            else q.words.push_back(t);
        }
        q.parts.push_back({filter, std::move(whole)});
        i += used;
    }
    return q;
}

std::u16string with_filter(std::u16string_view query, Filter f, std::u16string_view text) {
    std::u16string out;
    const auto add = [&](std::u16string_view s) {
        if (!s.empty()) (out += out.empty() ? u"" : u" ") += s;
    };
    for (const auto& p : parse_query(query, 0).parts)
        if (p.filter != f) add(p.text);
    add(text);
    return out;
}

bool matches_mask(std::u16string_view name, std::u16string_view mask) {
    std::size_t n = 0, m = 0, star = mask.npos, from = 0;
    while (n < name.size()) {
        if (m < mask.size() && mask[m] == u'*') star = m++, from = n;
        else if (m < mask.size() && (mask[m] == u'?' || mask[m] == name[n])) ++m, ++n;
        else if (star != mask.npos) m = star + 1, n = ++from;
        else return false;
    }
    while (m < mask.size() && mask[m] == u'*') ++m;
    return m == mask.size();
}

Found find(const Tree& tree, const Query& query, std::size_t limit, const std::atomic<bool>* stop,
           std::vector<bool>* marks) {
    Found out;
    if (marks) marks->assign(tree.size(), false);
    if (query.empty() || limit == 0) return out;
    const bool by_name = !query.words.empty() || !query.masks.empty();
    const bool by_date = query.changed_after != INT64_MIN || query.changed_before != INT64_MAX;
    const bool folders = by_name && !by_date && !query.type;

    const auto bigger = [&](NodeId a, NodeId b) {
        return tree[a].size != tree[b].size ? tree[a].size > tree[b].size : a < b;
    };
    std::u16string name;
    const auto named = [&](NodeId i) {
        name.assign(tree.name(i));
        for (char16_t& c : name) c = fold_name(c);
        return std::all_of(query.words.begin(), query.words.end(), [&](const auto& w) { return name.find(w) != name.npos; }) &&
               std::all_of(query.masks.begin(), query.masks.end(), [&](const auto& any) {
                   return std::any_of(any.begin(), any.end(), [&](const auto& mask) { return matches_mask(name, mask); });
               });
    };
    for (NodeId i = 1; i < tree.size(); ++i) { // корень хранит путь, а не имя
        if (stop && i % 4096 == 0 && stop->load(std::memory_order_relaxed)) break;
        const Node& n = tree[i];
        if (n.removed || (n.directory && !folders)) continue;
        if (n.size < query.min_size || n.size > query.max_size) continue;
        if (query.type && n.type != *query.type) continue;
        // Без даты файл не старый и не новый.
        if (by_date && (n.mtime <= 0 || n.mtime < query.changed_after || n.mtime > query.changed_before)) continue;
        if (by_name && !named(i)) continue;
        if (marks) (*marks)[i] = true;
        if (n.directory) {
            ++out.folders;
        } else {
            ++out.files;
            out.bytes += n.size;
        }
        if (out.best.size() == limit) {
            if (!bigger(i, out.best.front())) continue;
            std::pop_heap(out.best.begin(), out.best.end(), bigger);
            out.best.pop_back();
        }
        out.best.push_back(i);
        std::push_heap(out.best.begin(), out.best.end(), bigger);
    }
    std::sort_heap(out.best.begin(), out.best.end(), bigger);
    return out;
}

void spread_marks(const Tree& tree, std::vector<bool>& marks) {
    marks.resize(tree.size());
    for (NodeId i = 1; i < tree.size(); ++i) // родитель всегда раньше
        if (marks[tree[i].parent]) marks[i] = true;
}

Found find_by_name(const Tree& tree, std::u16string_view query, std::size_t limit, const std::atomic<bool>* stop) {
    return find(tree, parse_query(query, 0), limit, stop);
}

} // namespace diskcity
