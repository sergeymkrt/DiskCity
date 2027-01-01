<div align="center">

<img src="app/assets/logo.png" width="120" alt="DiskCity logo">

# DiskCity

**Your disk as a neon 3D city. Find what takes up space and clear it out.**

[![Latest release](https://img.shields.io/github/v/release/sergeymkrt/diskcity?label=release&color=ff4fa3)](https://github.com/sergeymkrt/diskcity/releases/latest)
[![Build](https://img.shields.io/github/actions/workflow/status/sergeymkrt/diskcity/build.yml?branch=master&label=build)](https://github.com/sergeymkrt/diskcity/actions/workflows/build.yml)
![Windows 10/11 and Linux](https://img.shields.io/badge/Windows%2010%2F11-and%20Linux-8f7bff)
![C++20](https://img.shields.io/badge/C%2B%2B-20-5ad8ff)

[Download](#download) · [Features](#features) · [Controls](#controls) · [Safety](#safety) · [Build](#building-from-source)

</div>

![A whole disk shown as a night city, with the folder table on the right](docs/images/city.jpg)

DiskCity scans a drive or a folder and builds a night city out of it:

- **A folder is a district**, and the folders inside it are its blocks.
- **A file is a building.** Its volume is exactly proportional to the file size.
- **Color is the file type**: video, games, archives, code, pictures, everything else.
- **Lit windows mean a fresh file.** Buildings that have not changed for years stand dark and weathered.

Tiny files are grouped into one building. When you delete something, its plot stays empty and the rest of the city does not move.

> [!NOTE]
> The interface is in Russian only for now. Button names below are given in English with the Russian label next to them where it helps. The screenshots show the built-in demo disk with made-up files.

## Download

Get the files from the [latest release](https://github.com/sergeymkrt/diskcity/releases/latest).

| System | File | Notes |
| --- | --- | --- |
| Windows 10/11 | `DiskCity-windows-x64-setup.exe` | Installs for the current user, no administrator rights. Updates itself. |
| Windows 10/11 | `DiskCity-windows-x64-portable.zip` | Unpack and run `DiskCity.exe`. Does not update itself. |
| Linux x86-64 | `DiskCity-linux-x64.tar.gz` | Unpack and run `DiskCity/DiskCity`. Cannot delete files yet. |

**Windows:** the program has no paid code signature, so SmartScreen may show a blue window on the first start. Choose "More info", then "Run anyway".

**Linux:** you need glibc 2.38 or newer (Ubuntu 24.04, Debian 13, Fedora 39), X11 or XWayland, and a Vulkan driver. The folder picker uses zenity or kdialog. Windows is the main platform. The Linux build has only been tested automatically, on a virtual display with a software GPU.

## Features

### Look around

Fly over the city, hover a building for its name and size, click it for details. Double-click a district to go inside. Folder names and sizes float above the districts.

![The largest file selected, with its card in the lower left corner](docs/images/file.jpg)

### Find what takes up space

The panel on the right has eight tabs about the current folder. Clicking a row takes you to its building.

| Tab | What it shows |
| --- | --- |
| Folders (Папки) | Size, share and number of files for each folder, sortable and expandable |
| Largest (Большие) | The 20 largest files |
| Old (Старые) | Files unchanged for 1, 2 or 5 years, largest first |
| Growth (Рост) | Folders that grew or shrank since an earlier scan |
| Tips (Советы) | Free disk space and where to look for more: Recycle Bin, cache, duplicates, old files, growth |
| Types (Типы) | How much space each file type takes |
| Cache (Кэш) | Temporary folders, browser and app caches, update leftovers, old installers |
| Duplicates (Копии) | Files that match byte for byte. Searches only when you ask |

Search results and the folder table can be saved as CSV for Excel.

### Recolor the city

Press <kbd>C</kbd> to color buildings by type, by age, or by what has changed since an earlier scan.

| By age: orange has not changed for over 3 years | By growth: what grew, appeared or shrank |
| --- | --- |
| ![City colored by file age](docs/images/age.jpg) | ![City colored by growth](docs/images/growth.jpg) |

### Search with filters

Press <kbd>Ctrl</kbd>+<kbd>F</kbd> and combine words with filters. Age and type filters are typed in Russian, and the button inside the search field offers ready-made ones.

| You type | It finds |
| --- | --- |
| `*.mp4;*.mkv` | Names matching either mask |
| `> 1 GB` or `<500mb` | Files larger than 1 GB, or smaller than 500 MB |
| `старше года` | Files not changed for over a year |
| `новее 10 дней` | Files changed in the last 10 days |
| `тип:видео` | Videos. Also `игры` (games), `архивы` (archives), `код` (code), `фото` (pictures), `прочее` (other) |

What you find glows in the city and everything else goes dark. The Old, Cache and Duplicates lists light up the same way. Press <kbd>C</kbd> to switch back to the usual colors.

![Archives found with *.zip glowing in a dark city](docs/images/found.jpg)

### Keep it up to date

- Rescan everything, or only one folder.
- Exclude folders from scanning. Nothing on the disk changes.
- Reopen recent folders from the start screen. Building colors, highlighting and folder names stay as you left them.
- Start a scan from the Explorer right-click menu (installed version only). On Windows 11 it is under "Show more options".

## Controls

| Action | Input |
| --- | --- |
| Pan | Left mouse button, or <kbd>W</kbd><kbd>A</kbd><kbd>S</kbd><kbd>D</kbd> / arrow keys (<kbd>Shift</kbd> is faster) |
| Rotate | Right or middle mouse button, or <kbd>Q</kbd> / <kbd>E</kbd> |
| Zoom to the cursor | Mouse wheel |
| Show details | Click |
| Fly to a building, enter a district | Double-click |
| Open the menu | Right-click |
| Go up one level | <kbd>Backspace</kbd> |
| Back and forward | <kbd>Alt</kbd>+<kbd>←</kbd> / <kbd>Alt</kbd>+<kbd>→</kbd>, or the side mouse buttons |
| See the whole city | <kbd>Home</kbd> |
| Search | <kbd>Ctrl</kbd>+<kbd>F</kbd> |
| Change building colors | <kbd>C</kbd> |
| Show or hide folder names | <kbd>L</kbd> |
| Show or hide panels | <kbd>Tab</kbd> |
| Rescan everything, or this folder | <kbd>F5</kbd>, or <kbd>Ctrl</kbd>+<kbd>F5</kbd> |
| Move the selected file to the Recycle Bin | <kbd>Delete</kbd> (asks first) |
| Cancel a scan, close a dialog, clear the selection | <kbd>Esc</kbd> |
| Help and frame counter | <kbd>F1</kbd> |

## Safety

- **Files only go to the Recycle Bin**, after a question that shows the full path and size. If a file does not fit there, or the drive has no Recycle Bin, DiskCity leaves it alone and says why.
- **One file at a time.** The only exception is a known cache, which can be cleaned as a whole after one question listing its folders and size.
- **System locations are locked.** Nothing can be deleted from Windows, Program Files, ProgramData or the root of the system drive.
- **No administrator rights.** Folders that cannot be read are skipped and counted.
- **Scanning does not open your files.** Links and junctions are not followed, and OneDrive files that exist only in the cloud are not downloaded. Only the duplicate search reads file contents.
- **No telemetry.** The installed version contacts GitHub to check for updates, which you can turn off in the settings. The portable and Linux versions never go online.

The exact rules are in [How DiskCity works](docs/how-it-works.md).

## Building from source

DiskCity is written in C++20 on top of [BambouI](https://github.com/Scrakk-Team/bamboui), pinned to one commit with two small patches. [GitHub Actions](.github/workflows/build.yml) builds and tests it on Windows and Linux. Every merge into `master` that passes becomes a release.

The scanner, layout, search, deletion rules and camera math build and test without BambouI or a GPU:

```sh
cmake -S . -B build -DDISKCITY_CORE_ONLY=ON
cmake --build build
ctest --test-dir build
```

For the full app on Linux, install the packages listed in the [workflow](.github/workflows/build.yml), then:

```sh
tools/build-bamboui.sh "$PWD/out/bamboui"
cmake -S . -B out/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBAMBOUI_DIR="$PWD/out/bamboui"
cmake --build out/build
```

On Windows, follow the `windows` job in the same file. It also needs Visual Studio and vcpkg.

To try the app without scanning anything, run it with `--demo 50000` for a made-up disk of 50,000 files.

| Folder | What is inside |
| --- | --- |
| `core/` | Scanner, file tree, layout, search, history, duplicates, deletion rules. Does not depend on BambouI |
| `scene/` | City model, camera, picking and the renderer |
| `app/` | Window, panels and background loading |
| `tests/` | Tests |
| `scan_tool/` | `DiskCityScan.exe`, which opens a flat plan of the city in the browser (Windows only) |
| `installer/`, `tools/` | Installer, packaging and CI scripts |
| `third_party/bamboui/` | Pinned commit and patches |
