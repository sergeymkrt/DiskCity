#!/usr/bin/env bash
# Запускает программу из архива так, как её запустит человек: из папки с
# кириллицей и пробелом. Экран и видеокарта здесь программные.
set -euo pipefail
archive=$(realpath "${1:?архив}")
mkdir -p "${2:?папка для снимков}"
shots=$(realpath "$2")
work=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null || true; rm -rf "$work"' EXIT
mkdir "$work/Проверка города"
tar -C "$work/Проверка города" -xzf "$archive"
app="$work/Проверка города/DiskCity/DiskCity"
export XDG_STATE_HOME=$work/state
log=$XDG_STATE_HOME/DiskCity/log.txt

exec 3>"$work/display.pipe.tmp"
Xvfb -displayfd 3 -screen 0 1400x900x24 -nolisten tcp 2>"$work/xvfb.log" &
# На загруженной машине GitHub экран иногда поднимается дольше 10 секунд.
for _ in $(seq 300); do [ -s "$work/display.pipe.tmp" ] && break; sleep 0.2; done
[ -s "$work/display.pipe.tmp" ] || { cat "$work/xvfb.log"; echo "Xvfb не запустился за минуту"; exit 1; }
DISPLAY=:$(cat "$work/display.pipe.tmp")
export DISPLAY
unset WAYLAND_DISPLAY

shot() { import -window root "$shots/$1.png" || echo "Снимок не вышел: $1"; }

# Начальный экран: список дисков. Город не нужен, поэтому закрываем сами.
"$app" 2>/dev/null &
pid=$!
sleep 6
shot start
kill -0 $pid 2>/dev/null || { cat "$log"; echo "Начальный экран закрылся сам"; exit 1; }
kill $pid
wait $pid 2>/dev/null || true

city() { # имя, что показать
    local name=$1 code=0
    shift
    rm -f "$log"
    timeout 240 "$app" "$@" --smoke 10 2>/dev/null &
    pid=$!
    for _ in $(seq 200); do
        grep -q fps "$log" 2>/dev/null && break
        kill -0 $pid 2>/dev/null || break
        sleep 1
    done
    sleep 4
    shot "city-$name"
    wait $pid || code=$?
    echo "== $name, код выхода $code"
    cat "$log"
    cp "$log" "$shots/log-$name.txt"
    [ $code -eq 0 ] || exit 1
}
city million --demo 1000000
city usr /usr

# Сверка сканера с find на той же папке: без ссылок и чужих дисков.
read -r files bytes < <(find /usr -xdev -type f -printf '%s %b\n' 2>/dev/null |
    awk '{n++; b = $2 * 512; s += $1 < b ? $1 : b} END {printf "%d %.0f\n", n, s}')
grep -q "files=$files bytes=$bytes " "$log" || { echo "find: файлов $files, байт $bytes, у нас иначе"; exit 1; }
echo "Совпало с find: файлов $files, байт $bytes"
