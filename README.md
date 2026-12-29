# Quickshell-C

An **unofficial** rewrite in C of [Quickshell](https://quickshell.outfoxxed.me), the toolkit for building desktop shells. It loads the same
QML configurations, without Qt.

**The original project:** [website](https://quickshell.outfoxxed.me) ·
[source code](https://git.outfoxxed.me/quickshell/quickshell) · [GitHub mirror](https://github.com/quickshell-mirror/quickshell)

> [!CAUTION]
> # AI-generated code
>
> **Most of this project was written by Claude.** It has not been fully reviewed by a human: use it at your own risk.

**Early version.** It runs one complete real configuration on Hyprland, but has seen little daily use. Several physical monitors, real PAM
passwords, polkit and greetd have not been tried yet. Keep the original installed.

## Why

One real configuration, at rest, same machine (Intel Iris Xe), measured in a private compositor:

| | Quickshell 0.3.2 (Qt 6.12) | C, CPU | C, Vulkan |
|---|---|---|---|
| Memory (PSS) | 141 MB | 31.5 MB | 45.9 MB |
| Memory (RSS) | 252 MB | 57 MB | 78 MB |
| CPU time in 10 s | 150 ms | 70 ms | 60-80 ms |
| Threads | 16 | 1 | 5 |

In that test 0.024 % of the pixels differed from the original. Your configuration will give other numbers.

## What is missing

- Whole Qt modules: `QtMultimedia`, `QtPositioning`, `QtNetwork`, `QtWebEngine`, `QtQuick3D`, Kirigami and other KDE modules.
- C++ QML plugins, custom shaders (`.qsb`), X11 panels.
- Controls always look like the Fusion style.

A configuration that needs one of these does not load, or loads without that part.

## Build

There are no prebuilt binaries: compile it, or use a package made for your distribution. You need gcc 14 or newer.

Arch Linux:

```sh
sudo pacman -S --needed base-devel git wayland libxkbcommon freetype2 harfbuzz fontconfig libpng libjpeg-turbo libwebp giflib zlib \
    systemd-libs libpipewire shaderc
```

Debian 13 (package names only, not tried yet):

```sh
sudo apt install build-essential git pkg-config libwayland-dev libwayland-bin libxkbcommon-dev libfreetype-dev libharfbuzz-dev \
    libfontconfig-dev libpng-dev libjpeg-dev libwebp-dev libgif-dev zlib1g-dev libsystemd-dev libpipewire-0.3-dev glslc
```

Then:

```sh
git clone https://github.com/ilPythoniano/Quickshell-C.git
cd Quickshell-C
make -j$(nproc)
```

### For packagers

- `make install DESTDIR=... PREFIX=/usr` installs `bin/quickshell` and the link `bin/qs`. These are the names the original uses, so the two
  packages conflict.
- `CFLAGS`, `CPPFLAGS` and `LDFLAGS` are taken from the environment.
- These libraries are opened with `dlopen` when a configuration needs them, so tools that look at linked libraries do not see them:
  `librsvg-2.so.2`, `libpipewire-0.3.so.0`, `libvulkan.so.1`, `libpam.so.0`, `libcurl.so.4`, `libwayland-cursor.so.0`.
- Nothing is downloaded during the build. QuickJS-ng and the Vulkan headers are included in `third_party/`.
- Only x86-64 has been tried.

## Try it

Stop the running shell first (`qs kill`), then:

```sh
./build/qs                       # ~/.config/quickshell, drawn on the CPU
QS_RENDERER=vulkan ./build/qs    # drawn with Vulkan
```

`Ctrl+C` ends it. The two programs do not see each other: `qs ipc` of the original cannot talk to an instance of this one.

## Install

```sh
make install PREFIX=$HOME/.local
```

If `~/.local/bin` comes before `/usr/bin` in the `PATH` of your compositor, autostart entries and key bindings that say `qs` now use this
version. To go back: `rm ~/.local/bin/qs ~/.local/bin/quickshell`.

A configuration is code that runs with your permissions, as with the original. Only load the ones you trust.

## Tests

```sh
make test                        # everything, with AddressSanitizer and UBSan
make test T="Views wl"           # only these
```

They run in a private compositor and session bus and never touch your session. They also need sway, dbus, grim, wl-clipboard,
ImageMagick and a GPU. The expected results of the QML scenes were written by real Qt.

## Licence

GNU LGPL, version 3 only, like the original [Quickshell](https://quickshell.outfoxxed.me): see [`LICENSE`](LICENSE). Parts come from other projects: see
[`THIRD_PARTY.md`](THIRD_PARTY.md).
