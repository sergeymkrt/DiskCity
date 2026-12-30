#!/usr/bin/env bash
# Скачивает зафиксированный BambouI, накладывает патчи, собирает libbamboo.so
# и складывает готовое в папку из первого аргумента.
set -euo pipefail
prefix=${1:?папка для готового BambouI}
source=${2:-out/bamboui-src}
root=$(cd "$(dirname "$0")/.." && pwd)
commit=$(tr -d '[:space:]' < "$root/third_party/bamboui/version.txt")

mkdir -p "$source"
git -C "$source" init -q
git -C "$source" fetch -q --depth 1 https://github.com/Scrakk-Team/bamboui "$commit"
git -C "$source" -c advice.detachedHead=false checkout -q -f FETCH_HEAD
for patch in "$root"/third_party/bamboui/patches/*.patch; do
    echo "Патч: $(basename "$patch")"
    git -C "$source" apply "$patch"
done

# IBus нужен только для ввода иероглифов и тянет за собой glib. Исполняемый стек
# запрещаем: новые дистрибутивы такую библиотеку не загружают.
cmake -S "$source" -B "$source/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DBAMBOO_DAWN_MODE=download -DBAMBOO_IME_IBUS=OFF \
    -DCMAKE_SHARED_LINKER_FLAGS="-Wl,-z,noexecstack"
cmake --build "$source/build" --target bamboo
cmake --install "$source/build" --prefix "$prefix" --component bamboo-sdk
cp "$source/LICENSE" "$prefix/BambouI-LICENSE.txt"
