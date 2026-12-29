# Changelog

## 0.1.0

First public version: a runtime for Quickshell 0.3.2 configurations written in C, without Qt. Most of it was written by
Claude.

- Own QML engine on QuickJS-ng, with the parts of Qt Quick, Layouts, Controls, Shapes, Effects and Particles that shells use.
- All Quickshell modules except X11: windows, Wayland, Hyprland, i3/Sway, PipeWire, MPRIS, notifications, tray, UPower, Bluetooth,
  networking, PAM, greetd and polkit.
- Same command line and `ipc` commands as the original.
- Drawing on the CPU (default) or with Vulkan (`QS_RENDERER=vulkan`).

Known gaps are listed in `README.md`. Try it next to the original before you replace anything.
