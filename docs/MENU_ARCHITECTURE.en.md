# XUOS Desktop Menu & Chrome-Style Browser Architecture

## 1. Apple macOS-Style Menu Ownership Model

In XUOS (**Xuanchuang / Lattice**, `org.xulang.lattice`), fixed desktop chrome components separate **System-owned** menus from **App-owned** menus, modeled on Apple macOS AppKit (`NSMenu`, `NSStatusItem`, `applicationDockMenu:`):

| Fixed Desktop Component | System-Owned (Lattice) | App-Owned (Declared in `apps/<app>/manifest.xun`) |
| :--- | :--- | :--- |
| **Top Menu Bar (Left)** | **XU Brand Menu** (About XUOS / Hallmark, System Settings, Wallpaper, Poweroff) + standard `Window` / `Help` slots | **`app_menu`**: Active app's own menu hierarchy (`<AppName>`, `File`, `Edit`, `View`, app-specific menus) |
| **Top Menu Bar (Right Tray / Status Bar)** | Fixed system controls (**Network**, **Memory**, **Beacon** Search, **Control Center**, **Clock**) | **`tray_menu`** (`NSStatusItem` extras): Optional lightweight status-bar items declared by apps (`Scope`, `Forge`, `Horizon`) |
| **Harbor / Dock Right-Click Menu** | Standard lifecycle items (**Open**, **Hide / Minimize**, **Quit**) below a divider | **`dock_menu`** (`applicationDockMenu:`): App-specific quick actions above the divider |

## 2. Declarative Manifest Contract (`apps/<app>/manifest.xun`)

Each `.xapp` bundle owns its own menu declarations inside `apps/<app>/manifest.xun`:

```ini
app_menu  = "Horizon,File,Edit,View,History,Bookmarks,Window,Help"
tray_menu = "HZ|Portal|br:horizon://home,xulang.org|br:xulang,Settings|br:horizon://settings"
dock_menu = "Open xulang.org|br:xulang,New Portal Tab|br:horizon://home,Horizon Settings|br:horizon://settings"
```

- **Least-Privilege Preserved**: `xkernel/xapp.xu` validates `caps = [...]` strictly (fail-closed) and ignores declarative UI metadata keys.
- **Dynamic Dispatch in Lattice**: Lattice parses `manifest.xun` directly from `/apps/<App>.xapp/manifest.xun` when rendering Harbor (Dock) right-click menus and Tray extras, merging app-owned items above the divider with system-owned items below.

## 3. Horizon Browser (`../horizon/`) — Chrome-Style Chrome Layout

Horizon (**Guanlan / Horizon**, `org.xulang.horizon`) adopts a Chrome-inspired layout:
- **Top Tab Strip**: Rounded browser tabs with close (`x`) buttons, `+` new tab button, and `Cmd+1..6` / `Cmd+T` / `Cmd+W` shortcuts.
- **Navigation & Omnibox Bar**: Back (`<`), Forward (`>`), Reload (`R`), Home (`H`), rounded pill **Omnibox** with protocol/TLS badge on the left and a **Chrome-style Star (`*` / `+`) Bookmark Toggle** on the right edge (persisting to `/tmp/bookmarks.txt` via Lattice Bootstrap IPC while keeping `XuBrowser.xapp` at least-privilege `vfs.ro`).
- **Chrome Overflow Menu (`⋮`)**: Far-right Chrome-style 3-dot button opening a floating dropdown with `New Tab (Cmd+T)`, `Bookmark This Page`, `View Source (Cmd+U)`, `Edit in Forge`, `Save HTML (Cmd+S)`, `Settings`, and `Close Horizon (Esc)`.
- **Bookmarks Bar**: Quick-access strip combining built-in shortcuts with user-starred URLs from `/tmp/bookmarks.txt`.
