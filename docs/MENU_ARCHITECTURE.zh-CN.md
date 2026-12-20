# XUOS 桌面菜单与 Chrome 风格浏览器架构规范

## 1. Apple macOS 风格菜单所有权模型

在 XUOS（**轩窗 / Lattice**，`org.xulang.lattice`）中，桌面固定界面的菜单组件严格区分**系统持有（System-owned）**菜单与**应用持有（App-owned）**菜单，整体模型对标 Apple macOS AppKit（`NSMenu`、`NSStatusItem`、`applicationDockMenu:`）：

| 固定桌面组件 | 系统持有（Lattice / 轩窗） | 应用持有（声明于 `apps/<app>/manifest.xun`） |
| :--- | :--- | :--- |
| **顶部菜单栏（左侧）** | **XU 品牌菜单**（关于 XUOS / 器铭 Hallmark、系统设置、壁纸、关机）+ 标准 `Window` / `Help` 槽位 | **`app_menu`**：当前活跃应用自身的菜单层级（`<AppName>`、`File`、`Edit`、`View` 及应用专属菜单） |
| **顶部菜单栏（右侧托盘 / 状态栏）** | 固定系统控件（**网络**、**内存**、**烛照 Beacon** 搜索、**控制中心**、**时钟**） | **`tray_menu`**（`NSStatusItem` 扩展项）：由应用声明的可选轻量状态栏项（`Scope`、`Forge`、`Horizon`） |
| **泊岸 Harbor / Dock 右键菜单** | 分割线下方的标准生命周期项（**打开**、**隐藏 / 最小化**、**退出**） | **`dock_menu`**（`applicationDockMenu:`）：分割线上方的应用专属快捷操作 |

## 2. 声明式清单契约（`apps/<app>/manifest.xun`）

每个 `.xapp` 应用包在 `apps/<app>/manifest.xun` 中声明自己的菜单配置：

```ini
app_menu  = "Horizon,File,Edit,View,History,Bookmarks,Window,Help"
tray_menu = "HZ|Portal|br:horizon://home,xulang.org|br:xulang,Settings|br:horizon://settings"
dock_menu = "Open xulang.org|br:xulang,New Portal Tab|br:horizon://home,Horizon Settings|br:horizon://settings"
```

- **最小权限保持不变**：`xkernel/xapp.xu` 仅对 `caps = [...]` 执行严格校验（Fail-Closed），并忽略声明式 UI 元数据键。
- **Lattice 动态分发**：Lattice 在渲染泊岸 Harbor（Dock）右键菜单与托盘扩展项时，直接从 `/apps/<App>.xapp/manifest.xun` 解析清单，并将应用持有项合并于分割线上方、系统持有项合并于分割线下方。

## 3. 观澜浏览器（`../horizon/`）—— Chrome 风格界面布局

观澜（**观澜 / Horizon**，`org.xulang.horizon`）采用受 Chrome 启发的浏览器布局：
- **顶部标签栏**：圆角浏览器标签页，带有关闭按钮（`x`）、新建标签按钮（`+`），并支持 `Cmd+1..6` / `Cmd+T` / `Cmd+W` 快捷键。
- **导航与多功能地址栏（Omnibox）**：包含后退（`<`）、前进（`>`）、刷新（`R`）、主页（`H`）、左侧带协议/TLS 徽标的圆角胶囊 **Omnibox**，以及右侧边缘的 **Chrome 风格星标（`*` / `+`）书签开关**（通过 Lattice 引导 IPC 持久化至 `/tmp/bookmarks.txt`，同时保持 `XuBrowser.xapp` 仅具最小权限 `vfs.ro`）。
- **Chrome 溢出菜单（`⋮`）**：位于最右侧的 Chrome 风格三点按钮，点击后展开浮动下拉菜单，包含 `New Tab (Cmd+T)`、`Bookmark This Page`、`View Source (Cmd+U)`、`Edit in Forge`、`Save HTML (Cmd+S)`、`Settings` 与 `Close Horizon (Esc)`。
- **书签栏**：将内置快捷入口与来自 `/tmp/bookmarks.txt` 的用户加星 URL 组合展示的快速访问栏。
