// modules: one registration function per source file that defines QML types.
#pragma once
void reg_item(void);      // Item, Rectangle, positioners, layouts
void reg_text(void);      // Text, TextInput, TextEdit, FontMetrics, FontLoader
void reg_edit(void);      // TextInput, validators (TextEdit to come); called by reg_text
void reg_image(void);     // Image, AnimatedImage, BorderImage
void reg_anim(void);      // animations, Behavior, State, Transition
void reg_input(void);     // MouseArea, handlers, Keys, Flickable, Shortcut
void reg_views(void);     // Repeater, ListView, GridView, ListModel, Loader, ...
void reg_shape(void);     // Shape and paths; calls the next two
void reg_controls(void); // QtQuick.Controls
void reg_particles(void); // QtQuick.Particles
void reg_dialogs(void); // QtQuick.Dialogs
void reg_worker(void);    // WorkerScript
void reg_sprite(void);    // AnimatedSprite, SpriteSequence
void reg_tableview(void); // TableView, TreeView, TableModel, TreeModel
void reg_quick_extra(void); // Accessible, Flipable, Application and other small QtQuick types
void reg_widgets(void);  // Quickshell.Widgets
void reg_qtcore_settings(void); // Settings, StandardPaths
void reg_objmodel(void); // ObjectModel, DelegateModel
void reg_models_extra(void); // DelegateChooser
void reg_pathview(void); // PathView, PathInterpolator
void reg_xmlmodel(void); // XmlListModel
void reg_palette(void);
void reg_folderlist(void); // Qt.labs.folderlistmodel
void reg_effects(void);   // MultiEffect, layer effects, Qt5Compat.GraphicalEffects
void reg_canvas(void);
void reg_qtcore(void);    // Timer, Connections, Binding, Component
void reg_window(void);    // PanelWindow, FloatingWindow, PopupWindow, Wlr*, lock
void reg_platform_menu(void); // QsMenuAnchor
void reg_qs_core(void);   // Quickshell
void reg_qs_io(void);     // Quickshell.Io
void reg_ipc(void);       // IpcHandler
void reg_wl_ext(void);    // Quickshell.Wayland extras, WindowManager
void reg_hyprland(void);  // Quickshell.Hyprland, Quickshell.I3
void reg_pipewire(void);
void reg_auth(void);      // Pam, Greetd, Polkit
void reg_notifications(void);
void reg_tray(void);      // SystemTray, DBusMenu
void reg_mpris(void);
void reg_upower(void);
void reg_bluetooth(void);
void reg_network(void);
void edit_fonts_changed(void); // a new font family: TextInput and TextEdit are laid out again
