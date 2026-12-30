#include "plan.hpp"

#include <cstdio>
#include <ctime>

using namespace diskcity;

std::string utf8(std::u16string_view s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        char32_t c = s[i];
        const bool pair = c >= 0xd800 && c < 0xdc00 && i + 1 < s.size() && s[i + 1] >= 0xdc00 && s[i + 1] < 0xe000;
        if (pair) c = 0x10000 + ((c - 0xd800) << 10) + (s[++i] - 0xdc00u);
        else if (c >= 0xd800 && c < 0xe000) c = 0xfffd; // непарный суррогат
        if (c < 0x80) out += char(c);
        else if (c < 0x800) out += {char(0xc0 | (c >> 6)), char(0x80 | (c & 63))};
        else if (c < 0x10000) out += {char(0xe0 | (c >> 12)), char(0x80 | ((c >> 6) & 63)), char(0x80 | (c & 63))};
        else out += {char(0xf0 | (c >> 18)), char(0x80 | ((c >> 12) & 63)), char(0x80 | ((c >> 6) & 63)), char(0x80 | (c & 63))};
    }
    return out;
}

std::string human(std::uint64_t bytes) {
    const char* units[] = {"Б", "КБ", "МБ", "ГБ", "ТБ"};
    double v = double(bytes);
    int u = 0;
    while (v >= 1024 && u < 4) v /= 1024, ++u;
    char buf[32];
    std::snprintf(buf, sizeof buf, u ? "%.1f %s" : "%.0f %s", v, units[u]);
    return buf;
}

namespace {

// Строка внутри <script>: «<» экранируем, чтобы имя файла не стало разметкой.
std::string json(std::u16string_view s) {
    std::string out = "\"";
    for (char c : utf8(s)) {
        char buf[8];
        if (c == '"' || c == '\\') out += '\\', out += c;
        else if (static_cast<unsigned char>(c) < 0x20 || c == '<') {
            std::snprintf(buf, sizeof buf, "\\u%04x", unsigned(c));
            out += buf;
        } else out += c;
    }
    return out + '"';
}

constexpr char kPage[] = R"html(
<canvas id=c></canvas><div id=t></div>
<style>
html,body{margin:0;height:100%;overflow:hidden;background:#0b0d1a;color:#dde3ff;font:14px Segoe UI,sans-serif}
canvas{display:block;margin:44px auto 0}
#h{position:fixed;top:0;left:0;right:0;padding:12px 16px;white-space:nowrap;overflow:hidden}
#h i{display:inline-block;width:10px;height:10px;margin:0 6px 0 18px}
#t{position:fixed;display:none;max-width:60vw;padding:8px 10px;background:#1a1f38;border:1px solid #46508a;
border-radius:6px;pointer-events:none;white-space:pre-line;overflow-wrap:anywhere}
</style>
<script>
const names=['прочее','видео','игры','архивы','код','картинки'];
const colors=['#7c86a8','#ff5aa9','#9a6bff','#ffb03a','#3ad6c0','#5ab0ff'];
const h=document.createElement('div');h.id='h';h.append(title);
names.forEach((n,i)=>{const s=document.createElement('i');s.style.background=colors[i];h.append(s,n)});
document.body.append(h);
const c=document.getElementById('c'),t=document.getElementById('t'),g=c.getContext('2d');
let size;
const px=v=>(v+500)/1000*size;
function draw(){
  size=Math.min(innerWidth-32,innerHeight-60);const r=devicePixelRatio;
  c.width=c.height=size*r;c.style.width=c.style.height=size+'px';g.scale(r,r);
  D.forEach(d=>{const l=16+Math.min(d[5],10)*5;g.fillStyle=`rgb(${l},${l+3},${l+22})`;
    g.fillRect(px(d[1]),px(d[2]),px(d[3])-px(d[1]),px(d[4])-px(d[2]))});
  B.forEach(b=>{g.fillStyle=colors[b[5]];
    g.fillRect(px(b[1]-b[3]/2),px(b[2]-b[4]/2),b[3]/1000*size,b[4]/1000*size)});
}
addEventListener('resize',draw);draw();
const path=i=>{let p=[];for(;;){p.unshift(D[i][0]);if(i==D[i][6])break;i=D[i][6]}
  return p.join('\\').replace('\\\\','\\')};
c.onmousemove=e=>{
  const x=e.offsetX/size*1000-500,z=e.offsetY/size*1000-500;
  const b=B.find(b=>Math.abs(x-b[1])<=b[3]/2&&Math.abs(z-b[2])<=b[4]/2);
  let s;
  if(b)s=(b[0]===0?'ещё '+b[9]+' файлов':b[0])+'\n'+b[6]+', '+names[b[5]]+(b[7]?', '+b[7]:'')+'\n'+path(b[8]);
  else{let i=-1;D.forEach((d,k)=>{if(x>=d[1]&&x<=d[3]&&z>=d[2]&&z<=d[4])i=k});
    if(i<0){t.style.display='none';return}s='Папка\n'+path(i)}
  t.textContent=s;t.style.display='block';
  t.style.left=Math.min(e.clientX+14,innerWidth-t.offsetWidth-8)+'px';
  t.style.top=Math.min(e.clientY+14,innerHeight-t.offsetHeight-8)+'px';
};
c.onmouseleave=()=>t.style.display='none';
</script>
)html";

} // namespace

bool write_plan(const std::filesystem::path& file, const Tree& tree, const City& city) {
#if defined(_WIN32)
    FILE* f = nullptr;
    if (_wfopen_s(&f, file.c_str(), L"wb") != 0) return false;
#else
    FILE* f = std::fopen(file.c_str(), "wb");
#endif
    if (!f) return false;
    const Node& root = tree[tree.root()];
    std::fprintf(f, "<!doctype html><html lang=ru><meta charset=utf-8><title>План города</title><body><script>\n");
    std::fprintf(f, "const title=%s+' \\u00b7 %s \\u00b7 файлов: %u';\n", json(tree.path(0)).c_str(),
                 human(root.size).c_str(), root.file_count);
    std::fprintf(f, "const D=[\n");
    for (const District& d : city.districts)
        std::fprintf(f, "[%s,%.3f,%.3f,%.3f,%.3f,%u,%u],\n", json(tree.name(d.node)).c_str(), d.x0, d.z0,
                     d.x1, d.z1, d.level, d.parent);
    std::fprintf(f, "];\nconst B=[\n");
    for (const Building& b : city.buildings) {
        char date[32] = "";
        const std::time_t when = b.mtime;
        if (const std::tm* parts = b.mtime > 0 ? std::localtime(&when) : nullptr)
            std::strftime(date, sizeof date, "%d.%m.%Y", parts);
        std::fprintf(f, "[%s,%.3f,%.3f,%.3f,%.3f,%d,'%s','%s',%u,%u],\n",
                     b.group ? "0" : json(tree.name(b.node)).c_str(), b.x, b.z, b.width, b.depth,
                     int(b.type), human(b.size).c_str(), date, b.district, b.file_count);
    }
    std::fprintf(f, "];\n</script>%s</body></html>", kPage);
    const bool ok = !std::ferror(f);
    return std::fclose(f) == 0 && ok;
}
