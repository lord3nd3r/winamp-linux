<p align="center">
  <img src="docs/images/winamp-banner.svg" alt="Winamp for Linux — green LCD, spectrum bars, lightning bolt" width="100%">
</p>

<p align="center">
  <a href="https://github.com/lord3nd3r/winamp-linux/releases/tag/v1.5.3"><img src="https://img.shields.io/github/v/release/lord3nd3r/winamp-linux?style=flat-square&color=39ff14&labelColor=14171b&label=release" alt="Release"></a>
  <a href="https://github.com/lord3nd3r/winamp-linux/actions/workflows/ci.yml"><img src="https://img.shields.io/github/actions/workflow/status/lord3nd3r/winamp-linux/ci.yml?style=flat-square&label=CI&labelColor=14171b" alt="CI"></a>
  <a href="LICENSE.md"><img src="https://img.shields.io/badge/license-GPL--2.0-39ff14?style=flat-square&labelColor=14171b" alt="GPL-2.0"></a>
  <img src="https://img.shields.io/badge/platform-Linux-39ff14?style=flat-square&labelColor=14171b&logo=linux&logoColor=39ff14" alt="Linux">
</p>

<p align="center"><strong>It really whips the llama's ass... on Linux.</strong></p>

<p align="center">
  A native Linux player with classic Winamp skins, experimental Winamp 5 layouts, a 10-band EQ and a playlist editor.<br>
  <a href="https://github.com/lord3nd3r/winamp-linux/releases/tag/v1.5.3">Latest binaries (v1.5.3)</a>
  ·
  <a href="#-download--install">Download</a>
  ·
  <a href="#-keyboard">Keys</a>
  ·
  <a href="CHANGELOG.md">Changelog</a>
</p>

<p align="center">
  <img src="docs/images/winamp-modern-diablo.png" alt="Winamp for Linux 1.5.1 playing Emberfall with the Diablo II: Resurrected skin, spectrum, equalizer and matching playlist" width="860"><br>
  <sub>Winamp 5 XML skin · Diablo II: Resurrected by <a href="https://winamp.spacecatsamba.com/">sambaneko</a> · Skin available separately</sub>
</p>

## ⚡ Now playing

Version **1.5.3** adds native chiptune and tracker playback and fixes the Media Library window frame. See [the changelog](CHANGELOG.md#153---2026-12-26) for details.

Drop files, load a `.wsz`, and hit play. Qt 6 (Qt 5 still builds) talks to GStreamer or FFmpeg. The next song is preloaded so the gap stays short. On Qt 6.8+ the spectrum, EQ, Milkdrop, and balance ride a PCM tap. Older Qt, including the AppImage, still plays; those four stay dark and the balance readout says ` (NO TAP)`.

## 🎧 Features

- **Skins.** Classic bitmaps from a folder or `.wsz` / `.zip`, plus experimental Winamp 5 XML layouts from folders or `.wal` archives. The skin you pick is remembered. A missing file falls back to the built-in default.
- **Playlist.** `.m3u`, `.m3u8`, `.pls`, and `.cue`. A cue sheet becomes one row per track. A matching `.cue` next to an audio file is used the same way. Footer time is the sum of local lengths from TagLib.
- **Queue.** In Jump to File, select a song and click **Queue** to play it after the current song. Multiple selections play in the order you queue them. Clearing the playlist also clears the queue.
- **Saving CUE tracks.** M3U and M3U8 exports include a `#WINAMP-CUE` comment with the track boundaries and title. Winamp Linux restores those boundaries when reopening the playlist. Players that ignore the comment may play the entire album for each entry.
- **Chiptunes & trackers.** Native playback for tracker modules (`.mod`, `.xm`, `.s3m`, `.it`, `.mptm`, `.stm`, `.mtm`, `.669`, `.med`, `.okt`, `.far`, `.ult`, `.amf`, `.dmf`, `.dsm`, `.mt2`, `.psm`, `.ptm`, `.umx`, `.mo3` via `libopenmpt`), console and VGM chiptunes (`.nsf`, `.nsfe`, `.spc`, `.gbs`, `.vgm`, `.vgz`, `.hes`, `.gym`, `.ay`, `.kss`, `.sap` via `libgme`), and Commodore 64 SID tunes (`.sid`, `.psid`, `.rsid` via `libsidplayfp`, playing ROM-free or using optional system C64 ROMs). Rendered PCM runs through Winamp's EQ, balance, spectrum, oscilloscope, and Milkdrop visualizers. Each decoder is optional at build time (`-DENABLE_CHIPTUNE=OFF` disables all three).
- **Discs.** Play Audio CD, Play DVD, and Play Blu-ray, when the matching libraries were found at build time. An audio CD becomes one playlist row per track (CD-Text when the disc has it) and plays through the normal player. DVD and Blu-ray open the main title in the video window. Encrypted discs need libdvdcss or AACS keys already on the system. The player does not include decryption software or keys. Without the libraries the menu items stay disabled.
- **Ticker.** Bitmap font for ASCII. A title the bitmap cannot draw (Cyrillic, for example) scrolls in a small system font.
- **EQ.** 10 bands plus preamp (George Yohng’s EQ10) when the PCM tap is on.
- **Shuffle / repeat.** Repeat cycles off → all → one. Previous follows the same wrap as Next.
- **Streams.** HTTP(S) with redirect and timeout limits.
- **MPRIS2.** Media keys on Qt 6 with D-Bus. Preferences can also bind system-wide shortcuts (off until you set one): the Wayland global-shortcuts portal, or X11 key grabs when xcb is available.
- **Plugins.** Python, out of process. Not a sandbox.
- **Desktop.** Tray, bookmarks, recent files, English / German / Spanish packs. Video files open in a skinned video window with a right-click menu (fullscreen, size, aspect, always on top).
- **Windows.** Snap and dock on X11 and XWayland. Native Wayland does not let the app place them.

## 📻 Download & install

[v1.5.3](https://github.com/lord3nd3r/winamp-linux/releases/tag/v1.5.3). Each distro package uses that system’s Qt. The AppImage is Ubuntu 22.04’s Qt 6.2: one file, no PCM tap.

| Distro | Package | Install |
|--------|---------|---------|
| Ubuntu 22.04 | [deb](https://github.com/lord3nd3r/winamp-linux/releases/download/v1.5.3/winamp-1.5.3-ubuntu-22.04.deb) | `sudo apt install ./winamp-1.5.3-ubuntu-22.04.deb` |
| Ubuntu 24.04 | [deb](https://github.com/lord3nd3r/winamp-linux/releases/download/v1.5.3/winamp-1.5.3-ubuntu-24.04.deb) | `sudo apt install ./winamp-1.5.3-ubuntu-24.04.deb` |
| Ubuntu Resolute | [deb](https://github.com/lord3nd3r/winamp-linux/releases/download/v1.5.3/winamp-1.5.3-ubuntu-resolute.deb) | `sudo apt install ./winamp-1.5.3-ubuntu-resolute.deb` |
| Ubuntu 26.10 | [deb](https://github.com/lord3nd3r/winamp-linux/releases/download/v1.5.3/winamp-1.5.3-ubuntu-stonking.deb) | `sudo apt install ./winamp-1.5.3-ubuntu-stonking.deb` |
| Debian Bookworm | [deb](https://github.com/lord3nd3r/winamp-linux/releases/download/v1.5.3/winamp-1.5.3-debian-bookworm.deb) | `sudo apt install ./winamp-1.5.3-debian-bookworm.deb` |
| Debian Trixie | [deb](https://github.com/lord3nd3r/winamp-linux/releases/download/v1.5.3/winamp-1.5.3-debian-trixie.deb) | `sudo apt install ./winamp-1.5.3-debian-trixie.deb` |
| Fedora 43 | [rpm](https://github.com/lord3nd3r/winamp-linux/releases/download/v1.5.3/winamp-1.5.3-fedora-43.rpm) | `sudo dnf install ./winamp-1.5.3-fedora-43.rpm` |
| Fedora 44 | [rpm](https://github.com/lord3nd3r/winamp-linux/releases/download/v1.5.3/winamp-1.5.3-fedora-44.rpm) | `sudo dnf install ./winamp-1.5.3-fedora-44.rpm` |
| Fedora 45 | [rpm](https://github.com/lord3nd3r/winamp-linux/releases/download/v1.5.3/winamp-1.5.3-fedora45.rpm) | `sudo dnf install ./winamp-1.5.3-fedora45.rpm` |
| openSUSE Tumbleweed | [rpm](https://github.com/lord3nd3r/winamp-linux/releases/download/v1.5.3/winamp-1.5.3-opensuse-tumbleweed.rpm) | `sudo zypper install ./winamp-1.5.3-opensuse-tumbleweed.rpm` |
| Arch Linux | [pkg](https://github.com/lord3nd3r/winamp-linux/releases/download/v1.5.3/winamp-1.5.3-arch.pkg.tar.zst) | `sudo pacman -U winamp-1.5.3-arch.pkg.tar.zst` |
| AppImage | [AppImage](https://github.com/lord3nd3r/winamp-linux/releases/download/v1.5.3/Winamp-1.5.3-x86_64.AppImage) | `chmod +x Winamp-1.5.3-x86_64.AppImage && ./Winamp-1.5.3-x86_64.AppImage` |

Matching `.tar.gz` files (and the AppImage `.zsync`) sit on the same release. No FUSE: `APPIMAGE_EXTRACT_AND_RUN=1 ./Winamp-1.5.3-x86_64.AppImage`.

Arch needs Extra’s **`projectm` 3.1.12**, which the package depends on. Do not swap in `libprojectm` 4.x.

## Now Playing for IRC

[Download now_playing.py 2.1](https://github.com/lord3nd3r/winamp-linux/releases/download/v1.5.2/now_playing.py) to share the current track and playback progress. The script reads Winamp over MPRIS on Linux. Load it in your IRC client and keep Winamp running in the same desktop session.

- **NUchat** — Choose **Scripts → Load Script** and select `now_playing.py`. For automatic loading, copy it to `~/.config/NUchat/scripts/`.
- **HexChat** — Enable the Python 3 plugin, copy the file to `~/.config/hexchat/addons/` and restart HexChat.

Use `/winamp preview` to check the result privately. Use `/winamp` to send it to the current channel or query. `/np list` shows detected players.

[Source, license and more commands](https://github.com/lord3nd3r/irc-now-playing/tree/43454964ca2f45ee76c734a0303751b2a9d9b061)

## 🦙 Skins

<p align="center">
  <img src="winamp.png" alt="Classic Winamp main window, equalizer and playlist" width="720">
</p>

Preferences saves the archive or folder you chose and loads it next time. Classic `.wsz` packs from [skins.webamp.org](https://skins.webamp.org/) are the usual source. The player reads them in-process (no `unzip` program). If that file is gone, you get the built-in default.

For Winamp 5 skins, place a `.wal` archive or a folder containing `skin.xml` in `~/.winamp/skins/`. Open **Preferences → Skins → Modern Skins** and double-click the entry. Switch back under **Classic Skins → Winamp Default**.

The XML renderer supports main layouts, groups, bitmap controls, text, spectrum bars and common playback and EQ actions. MAKI scripts do not run. Scripted animations, custom fonts and some controls may differ from Windows. Skins with built-in EQ and playlist panels hide their standalone counterparts. Use **Alt+G** and **Alt+E** to toggle the panels. Scroll the embedded playlist with the mouse wheel. Diablo II: Resurrected uses its own standalone playlist frame. The player remembers its size separately from the classic playlist. Switching back restores the classic windows.

### HeadAMP and inline AVS

HeadAMP's yellow star switches between Advanced Visualization Studio (AVS) and the spectrum. Click the moving AVS display to cycle through four presets. This uses playback audio on Qt 6.8+ and does not capture a microphone.

Release packages omit the optional helper. For a local x86 Linux build, run `packaging/avs/build.sh build` after configuring the player. This optional step downloads a pinned [vis_avs](https://github.com/grandchild/vis_avs) revision and builds its 32-bit helper. It needs Git, Ninja, CMake, a multilib C++ compiler and the 32-bit libuuid development package. Keep the resulting `build/avs/` directory beside the executable. Without the helper, the skin uses its spectrum display.

## 📊 Milkdrop

Visualization is projectM (`libprojectM` 3.x). Samples need the Qt 6.8 PCM tap, so the AppImage opens the window without live audio. Presets are loaded from `../share/projectM/presets` next to the binary, then `/usr/local` and `/usr`. On real Arch hardware, playback, the spectrum, the EQ, and Milkdrop all ran with Qt 6 and projectM 3.1.12.

## 🔧 Quick build

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C build
./build/winamp
```

Qt 6 is preferred. Qt 5: `-DCMAKE_DISABLE_FIND_PACKAGE_Qt6=ON`. Packages, tests, and the distro matrix are in [docs/BUILDING.md](docs/BUILDING.md) and [docs/CI.md](docs/CI.md).

## ⌨ Keyboard

| Key | Action |
|-----|--------|
| `Z` `X` `C` `V` `B` | Previous, play, pause, stop, next |
| `Space` | Play / pause |
| `←` `→` | Seek ±5 s |
| `↑` `↓` `+` `−` | Volume |
| `S` `R` | Shuffle, repeat cycle |
| `L` / `Ctrl+L` | Open file / play location |
| `J` / `Ctrl+J` | Jump to file / jump to time |
| `Ctrl+E` | EasyMove (drag a window from any non-control) |
| Preferences → Global Hotkeys | System-wide play/pause, stop, next, previous, volume, show/hide. Off until a binding is turned on |
| `Ctrl+D` `Ctrl+W` `Ctrl+T` | Double size, shade, always on top |
| `Ctrl+P` `Alt+3` | Preferences, file info |
| Playlist `Enter` `Del` | Play selection, remove |
| `Ctrl+Del` | Crop to selection |
| `Ctrl+Shift+1/2/3` | Sort by title, filename, path |

Terminal UI: `winamp --tui`. Keys for that mode are in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md#terminal-mode---tui).

## 📚 More

| | |
|--|--|
| [CHANGELOG.md](CHANGELOG.md) | What changed |
| [CONFIGURATION.md](CONFIGURATION.md) | `winamp.conf` and paths |
| [docs/BUILDING.md](docs/BUILDING.md) | Dependencies, Qt 5 / Qt 6, packages, tests |
| [docs/CI.md](docs/CI.md) | CI and the release distro matrix |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | Components, CLI, terminal UI, limits |
| [CONTRIBUTING.md](CONTRIBUTING.md) | How to send a change |
| [PLUGIN_DEVELOPMENT.md](PLUGIN_DEVELOPMENT.md) | Python plugin API |

Plugins live in `~/.config/winamp/plugins/*.py`. Settings live in `~/.config/winamp/winamp.conf`.

<p align="center">
  <a href="https://3nd3r.net/cashapp"><img src="https://img.shields.io/badge/Donate-Cash%20App-00d632?style=flat-square&logo=cashapp&logoColor=white&labelColor=14171b" alt="Cash App"></a>
  <a href="https://3nd3r.net/venmo"><img src="https://img.shields.io/badge/Donate-Venmo-008cff?style=flat-square&logo=venmo&logoColor=white&labelColor=14171b" alt="Venmo"></a>
  <a href="https://3nd3r.net/btc"><img src="https://img.shields.io/badge/Donate-BTC-f7931a?style=flat-square&logo=bitcoin&logoColor=white&labelColor=14171b" alt="BTC"></a>
</p>

## License

[GNU GPL v2.0](LICENSE.md).

Winamp and the llama line are trademarks of their owners. This is an independent Linux player in that style. It is not affiliated with or endorsed by Winamp or Llama Group.

EQ10 is George Yohng’s algorithm. Milkdrop visuals go through projectM. The UI toolkit is Qt.
