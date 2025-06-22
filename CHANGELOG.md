# Changelog

This documents user relevant changes, closed issues from
(Gitlab)[https://gitlab.gnome.org/jpu/casilda/-/issues/] and 
packaging changes like new dependencies or build system changes.

Casilda used even/odd minor numbers to differentiate between stable and
development releases.

## 0.9.0

2025-06-22 - Native rendering Release!

 - Fix rendering glitch on resize
 - Do not use wlr scene layout
 - Render windows and popups directly in snapshot()
 - Position windows on center of widget
 - Position transient windows on center of parent
 - Fix unmaximize

### Issues

 - #11 "Resource leak causing crash with dmabuf"
 - #3 " Unmaximize not working properly"

## Packagin

 - Do not install private header casilda-wayland-source.h

## 0.3.0

2025-05-27 - Dmabuf Release!

 - Add dmabuf support (Val Packett)
 - Added vapi generation (PaladinDev)
 - Add library soname (Benson Muite)

### Issues

 - #2 "Add dmabuff support" (Val Packett)
 - #9 "Bad performance"
 - #10 "Add a soname to shared library" (Benson Muite)

## 0.2.0

2024-09-13 - First Stable Release

 - Rename and cleanup CmbCompositor from Cambalache into its own library
