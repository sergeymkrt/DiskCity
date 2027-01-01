# How DiskCity works

Details that do not fit in the [README](../README.md): what exactly is counted, compared, deleted and sent.

- [Scanning](#scanning)
- [Growth](#growth)
- [Duplicates, old files and cache](#duplicates-old-files-and-cache)
- [Highlighting and tips](#highlighting-and-tips)
- [Deleting](#deleting)
- [Updates](#updates)
- [Files DiskCity keeps](#files-diskcity-keeps)
- [Rendering](#rendering)
- [Notes on BambouI](#notes-on-bamboui)

## Scanning

- Files are not opened during a scan, only folders are listed. Links, junctions and mount points are skipped.
- A file that exists only in the cloud takes 0 bytes. Compressed and sparse files count as the space they take on disk.
- Windows quietly compresses some of its own programs (`compact /exe`). They count at full size, as in Explorer, because finding the real size would mean opening every file.
- Each hard link counts separately, as in Explorer, so the Windows folder looks bigger than the space it takes.
- Folders on the "Do not scan" (Не сканировать) list are not opened. If you pick such a folder as the scan target itself, it is scanned.
- On Linux the scan does not enter other drives, or `/proc` and `/sys`, inside the chosen folder. Pick each drive separately.
- The volume of a building is exactly proportional to the file size. After a deletion the plot stays empty and other buildings do not move.

## Growth

- After a scan, sizes of folders from 1 MB are saved on your computer. A snapshot holds only folder names and sizes and is not sent anywhere.
- Up to four snapshots are kept for each place: the last two, the very first, and one in between. By default the comparison uses the latest one that is over 12 hours old.
- Each change is assigned to one folder, the deepest one where it reaches 10 MB (less in small folders). Smaller changes add up in the folder above.
- Folders that could not be read then or now, and folders on the "Do not scan" list, are not compared.
- Rescanning one folder does not save a snapshot, because its parts would come from different times.

## Duplicates, old files and cache

- Files count as duplicates only if they match byte for byte. Files from 1 MB with the same size are compared, read-only, and only when you press the button. Hard links are not duplicates.
- Files that exist only in the cloud are not opened, so OneDrive downloads nothing.
- Duplicates and old files are not searched for in system folders, games and the Recycle Bin.
- Before deleting a duplicate, DiskCity checks that another copy is still in place and shows where it is.
- Caches are recognized by known locations, listed in [`core/src/overview.cpp`](../core/src/overview.cpp). Your own folder named Cache does not count.
- "Clean…" (Очистить…) moves one kind of cache to the Recycle Bin after one question with all its folders and the total size. The folders themselves stay.
- Cleaning leaves busy files, links, cloud files and paths longer than 259 characters alone. In temporary folders it also leaves anything newer than a day. It stops if the Recycle Bin fills up.
- Cache inside Windows, Program Files and ProgramData, installers, unfinished downloads and update leftovers are not cleaned this way.

## Highlighting and tips

- All matches glow, not only the ones that fit in the list. A folder found by name glows with everything inside it.
- A building of grouped small files glows more strongly the more of its size matches.
- The Old, Cache and Duplicates lists, and an opened type in Types, light up their files too. The last option next to "Building colors" (Цвет зданий), or the <kbd>C</kbd> key, turns this on and off.
- The amounts in Tips (Советы) overlap: an old file may also be a duplicate. So they are not added up.
- The Recycle Bin size is for the scanned drive and shows only on Windows. DiskCity opens the bin but never empties it.

## Deleting

- Works only on Windows so far. The Linux version has no delete button.
- Files go only to the Recycle Bin, after a question with the full path and size. Administrator rights are never requested.
- Deleting is blocked in Windows, Program Files, ProgramData and directly in the root of the system drive. The real path is compared, so links, `subst` and short names do not get around the block.
- If a file would not fit in the Recycle Bin, or the drive has none, it is not deleted and DiskCity explains why. When the bin is nearly full, Windows silently erases older files from it, so that case is refused too.
- The file is checked again right before deletion. If it has changed or been replaced, it stays. Afterwards DiskCity makes sure the file really is in the Recycle Bin.
- Cloud-only files, links, paths of 260 characters or more (Windows would erase such a file past the bin) and names that Explorer would misread are not deleted.
- The building collapses only after the file has really reached the Recycle Bin.

## Updates

- Only the installed Windows version updates itself. At startup and then every 6 hours it reads `update.txt` from the latest GitHub release, and downloads the installer if there is a newer version.
- The new version installs quietly when you close the window, or at once with the "Update now" (Обновить сейчас) button. In that case the app reopens by itself.
- With updates turned off in the settings, the app does not go online until you press "Check for updates" (Проверить обновления). The portable and Linux versions never go online.
- Nothing is sent apart from the request to GitHub.
- The installer is checked against the size and SHA-256 in `update.txt` before it runs. This protects against a damaged download, not against a compromised repository. That would take a paid code signature.
- If an update fails to install, the app does not retry that version on its own, only when you press the button.

## Files DiskCity keeps

| What | Windows | Linux |
| --- | --- | --- |
| Log | `%LOCALAPPDATA%\DiskCity\log.txt` | `~/.local/state/DiskCity/log.txt` |
| Settings, the "Do not scan" list and the last 8 scanned places | `%LOCALAPPDATA%\DiskCity\settings.txt` | `~/.local/state/DiskCity/settings.txt` |
| Scan snapshots | `%LOCALAPPDATA%\DiskCity\scans` | `~/.local/state/DiskCity/scans` |
| Installer log | `%LOCALAPPDATA%\DiskCity\update\setup.log` | |

A place leaves the recent list when you press the cross next to it on the start screen. The list is not sent anywhere.

If you start the app from a terminal, log messages go there instead. Uninstalling removes the snapshots and settings.

## Rendering

1. The city, debris and sky are drawn into a separate texture with 4x antialiasing. Its alpha channel holds the glow strength.
2. Five downscaling steps turn the glowing parts into a halo.
3. The city and the halo are combined into the window frame.

The shaders in [`scene/src/shaders.hpp`](../scene/src/shaders.hpp) have no clock: the picture depends only on the camera and the progress of animations. Once animations end and the camera stops, no frames are drawn.

The renderer lives in its own library, `diskcity_scene`. The app sees only `scene.hpp`, so the renderer can be replaced. Picking with a ray (BVH) and visibility culling work without a GPU and are covered by tests.

`bench-no-vsync.cmd` (`bench-no-vsync.sh` on Linux) measures speed on a made-up disk of a million files without the monitor's refresh limit.

`app/assets/` holds the heading fonts (Unbounded, Inter) and the logo. It ships next to the program. Without it everything works but looks plainer.

## Notes on BambouI

Things learned the hard way, useful when changing the window or the renderer:

- `Scene3D` resends every object each frame and does not notice camera movement, so the city is drawn through `NativeSurface` in `GPU_COMMANDS` mode.
- That mode lacks a depth buffer, antialiasing and rendering to your own textures. `patches/0001-native-surface-targets.patch` adds all three.
- Updating a label through `Signal` in the same frame as scene movement loses the scene frame. Use `set_paint_update` instead.
- If panels are rebuilt without redrawing the city, a new card appears in pieces. So `request_repaint` always goes together with the scene's `request_invalidate`.
- A card without its own `on_hover_move` lets hover through to the city below it.
- `focusable(true)` wakes the window twice a second, so dragging is done with `on_drag_xy`.
- BambouI can download fonts from the network through OpenSSL. `patches/0002-no-openssl.patch` removes that code and two extra DLLs.
