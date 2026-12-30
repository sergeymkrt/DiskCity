#!/usr/bin/env bash
# Собирает папку DiskCity и архив: распаковал и запустил.
set -euo pipefail
build=${1:?папка сборки}
bamboui=${2:?папка BambouI}
out=${3:?куда положить}
dir=$out/DiskCity
rm -rf "$dir"
mkdir -p "$dir/lib"

cmake --install "$build" --prefix "$dir" --strip
cp -L "$bamboui"/lib/libbamboo.so "$dir/lib/"
cp "$bamboui/BambouI-LICENSE.txt" "$dir/"
# ICU в каждом дистрибутиве своей версии, поэтому берём с собой.
ldd "$dir/lib/libbamboo.so" | awk '/libicu/ {print $3}' | xargs -I{} cp -L {} "$dir/lib/"
cp /usr/share/doc/libicu-dev/copyright "$dir/ICU-LICENSE.txt"
strip "$dir/lib/libbamboo.so"
patchelf --set-rpath '$ORIGIN' "$dir"/lib/*.so*

# Замер: выдуманный диск на миллион файлов, без ограничения частотой монитора.
printf '#!/bin/sh\nexec "$(dirname "$0")/DiskCity" --demo 1000000 --no-vsync --spin\n' > "$dir/bench-no-vsync.sh"
chmod +x "$dir/bench-no-vsync.sh"

# Снаружи допустимо только то, что есть в любом дистрибутиве с рабочим столом.
extern=$(for f in "$dir/DiskCity" "$dir"/lib/*; do readelf -d "$f"; done | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' | sort -u)
for lib in $extern; do
    [ -e "$dir/lib/$lib" ] && continue
    case $lib in
        libc.so.6 | libm.so.6 | libgcc_s.so.1 | libstdc++.so.6 | ld-linux-x86-64.so.2 | libX11.so.6) ;;
        *) echo "Лишняя зависимость: $lib" >&2; exit 1 ;;
    esac
done
if readelf -lW "$dir"/lib/*.so* | grep -q 'GNU_STACK.*RWE'; then
    echo "Библиотека требует исполняемый стек" >&2
    exit 1
fi
echo "Нужны версии не старше: $(objdump -T "$dir/DiskCity" "$dir"/lib/* | grep -oE '(GLIBC|GLIBCXX)_[0-9.]+' | sort -Vu |
    awk -F_ '{v[$1]=$0} END {for (k in v) printf "%s ", v[k]}')"
tar -C "$out" --owner=0 --group=0 -czf "$out/DiskCity-linux-x64.tar.gz" DiskCity
ls -l "$dir" "$dir/lib" "$out/DiskCity-linux-x64.tar.gz"
