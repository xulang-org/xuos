# XUOS Core & Desktop Applications Naming Specification

> **Version**: v2.0  
> **Revision Date**: 2026-12-03  
> **Brand System**: **`XU`** · **`XUOS`** · **`XUUI`** · **`XUPKG`** · **`XUDOCS`** · **`XUFLOW`**  
> **Scope**: Covers all built-in `xuos` applications plus the complete **96 core desktop applications** and **10 kernel subsystem codenames** (106 entries total)  
> **Cultural Lineage**: Extends [`VI_MANUAL.md`](../../xu/brand/VI_MANUAL.md) (v2.6.0) ("Oracle-Bone Bronze & Stone · Rice-Paper Cinnabar · Precision & Restraint"), echoing the three technical pillars of the `XU` language: **ROCK-SOLID · ZERO GC · SUPERSONIC**

---

## Contents

1. [1. Brand Lineage & Naming Philosophy](#1-brand-lineage--naming-philosophy)
2. [2. Implemented Surfaces in `xuos` (Quick Mapping)](#2-implemented-surfaces-in-xuos-quick-mapping)
3. [3. Complete OS Core Application Naming Matrix (96 Entries)](#3-complete-os-core-application-naming-matrix-96-entries)
   - [3.1 Desktop & System Core (16 Entries)](#31-desktop--system-core-16-entries)
   - [3.2 Office Suite & Productivity (18 Entries)](#32-office-suite--productivity-18-entries)
   - [3.3 Network, Communication & Continuity (11 Entries)](#33-network-communication--continuity-11-entries)
   - [3.4 Developer, Virtualization & Engineering (12 Entries)](#34-developer-virtualization--engineering-12-entries)
   - [3.5 System Admin, Security, Privacy & Hardware (16 Entries)](#35-system-admin-security-privacy--hardware-16-entries)
   - [3.6 Media, Photography & Creation (11 Entries)](#36-media-photography--creation-11-entries)
   - [3.7 Daily Life, IoT & Personal (12 Entries)](#37-daily-life-iot--personal-12-entries)
4. [4. Kernel & System Service Cultural Codenames (Architecture Appendix · 10 Entries)](#4-kernel--system-service-cultural-codenames-architecture-appendix--10-entries)
5. [5. Paired Motifs & Naming Families](#5-paired-motifs--naming-families)
6. [6. UI Presentation, i18n & Engineering Rules](#6-ui-presentation-i18n--engineering-rules)

---

## 1. Brand Lineage & Naming Philosophy

### 1.1 Cultural Roots & Brand DNA of *Xu*

`XU` is the *Xu* programming language and `XUOS` is the *Xu* Operating System. In classical Chinese literature, the character *Xu* carries four layered meanings that interlock tightly with the `XU` Visual Identity Manual (`VI_MANUAL.md` v2.6.0) and its systems philosophy:

1. **Shang Dynasty Academy (*Yin Xu*)**: *Mencius (Teng Wengong I)* records that "the Xia called it *Xiao*, the Shang (*Yin*) called it *Xu*, and the Zhou called it *Xiang*"—*Xu* was the name of the Shang academy, sharing a common lineage with the **Shang oracle-bone and bronze-inscription motif** of the official `XU` mark; *Shuowen Jiezi* defines *Xu* as "east and west enclosing walls," symbolizing architectural order and structural rigor.
2. **Universal Order (*Wanwu Youxu*)**: *Book of Changes (I Ching)* and *Book of Rites (Liji)* advocate disciplined order—mirroring `XU`'s compile-time ownership and borrow checking, Zero-GC deterministic lifetimes, explicit flow operators (`<<` / `>>`), and the crisp layer boundaries of the `XUOS` microkernel.
3. **Temporal Sequence (*Shixu Liuzhuan*)**: The ordered succession of the four seasons—corresponding to multi-core QoS priority scheduling, concurrent channel communication, and deterministic microkernel cadence.
4. **Opening Preface (*Qimu Xuzhang*)**: *Xu* as in *Lantingji Xu* (*Preface to the Poems Composed at the Orchid Pavilion*) and *Tengwangge Xu*—signifying the start of a system and the opening of a new chapter.

Visually, inheriting `VI_MANUAL.md`'s **Cinnabar Bronze Red**, **Rice-Paper Titanium White**, **Obsidian Black**, and **Graphite Carbon**, the naming system upholds **precision, restraint, dignity, and warmth**, avoiding hyperbolic phrasing.

### 1.2 Five Naming Principles

1. **Two-Syllable Classical Elegance**: All **96** core applications carry standardized two-character Chinese brand names matching Mandarin disyllabic cadence while fitting Dock tooltips, top menu bars, and Swiss-grid typography.
2. **Zero Obscure Characters**: Drawn exclusively from pre-Qin through Ming-Qing classics, ancient instruments, and ritual institutions (*I Ching*, *Rites of Zhou*, *Book of Rites*, *Analects*, *Mencius*, *Shuowen Jiezi*, *Tiangong Kaiwu*, *Yingzao Fashi*, *Records of the Grand Historian*), ensuring immediate readability without archaic variants or fantasy tropes.
3. **Poetic & Intuitive**: Every name conveys both cultural imagery and immediate functional intuition (e.g., *Lanwei* / **Glance** for Quick Look, *Suanchou* / **Abacus** for Calculator, *Guanxiang* / **Scope** for Activity Monitor), organized into paired motif families (*Xumu / Xunxu*, *Guicang / Guichen*, *Lingtai / Pantai*, *Tiangong / Yingzao*, *Wenxin / Jibu / Xumu*, *Qiming / Shijin / Fujie / Chongguan / Shendu*).
4. **Dual-Track English Naming**: Every entry carries a concise single-word **English Brand Name** (unique across all **106 entries**, used for `en-US` menu bars, Dock labels, and Bundle IDs) alongside **Standard Pinyin** (used for romanized brand narrative and pronunciation reference).
5. **Brand Wordmark Boundaries**: All product and sub-brand wordmarks remain strictly uppercase: **`XU`**, **`XUOS`**, **`XUUI`**, **`XUPKG`**, **`XUDOCS`**, **`XUFLOW`**.

### 1.3 Implementation Status Tiers

| Status Tag | Meaning |
| :--- | :--- |
| **`Built-in`** | Already has a runnable UI or entry point in the current `xuos` codebase (with source paths). |
| **`Partial`** | Kernel subsystem or inline desktop entry exists and will later graduate into a standalone desktop app. |
| **`Near-Term Core (P1)`** | First batch of core apps required for daily desktop use. |
| **`Full Desktop (P2)`** | Advanced essential apps for full modern desktop productivity, creation, and continuity. |

### 1.4 Eight Cultural Imagery Streams

| Category | Cultural Lineage | Representative Motifs (Pinyin) |
| :--- | :--- | :--- |
| **Desktop & System Core** | Central Architecture · Measured Craft | Guīcáng, Shūjī, Guīdù, Qìmíng, Xuānchuāng, Dàguān, Zhǐshuǐ, Zhīxíng |
| **Office Suite & Productivity** | Scholar's Studio · Classical Canon | Sùjiān, Wénxīn, Jìbù, Xùmù, Shāpán, Huózì, Xúnxù, Shuōwén |
| **Network, Communication & Continuity** | Maritime Voyaging · Courier Posts | Guānlán, Hóngyàn, Língxī, Rúwù, Qīngzhōu, Línjìng, Tóngzhōu, Dǐbào |
| **Developer, Virtualization & Engineering** | *Tiangong Kaiwu* · Craft & Metallurgy | Lìngtái, Pántái, Tiāngōng, Yíngzào, Jiàokān, Hútiān, Qiūháo, Hòufēng |
| **Admin, Security, Privacy & Hardware** | Celestial Observation · Tallies & Vaults | Guānxiàng, Shílù, Sùguāng, Shìjīn, Fǔkù, Fújié, Chóngguān, Shèndú |
| **Media, Photography & Creation** | Six Classical Arts · Mineral Pigments | Shíyǐng, Chéngjìng, Liúzhēn, Xiángē, Liúyǐng, Cáiyún, Lǜlǚ, Tàyǐng |
| **Daily Life, IoT & Personal** | Cartography · Seasons & Almanacs | Qíngyǔ, Yútú, Sīnán, Luòmò, Wú'ài, Wènjīn, Ānjū, Lèyóu |
| **Kernel & Services (Appendix)** | Warp & Weft · Bedrock Twin Jades | Xuánshū, Sīchén, Língqú, Jiédù, Xūmí, Qīngjiǎn, Bǎiqì, Shuāngbì |

---

## 2. Implemented Surfaces in `xuos` (Quick Mapping)

The table below maps existing Dock entries, windows, overlays, and consoles in `xuos` to their canonical bilingual names:

| `xuos` Location / Identifier | Legacy UI Label | Source Ownership | Pinyin | English Brand Name | Notes |
| :--- | :--- | :--- | :--- | :--- | :--- |
| Dock `#0` / `wid=0` | `Finder` | `userprog/desktop/aqua_ux.xu` | Guīcáng | **Folio** | Manages `XUOS HD`, `XuFS`, `APFS`, and `9P` shared directories |
| Dock `#1` | `XUUI Studio (#ui/widgets)` | `userprog/desktop/main.xu` | Yíngzào | **Atelier** | Official `#ui/widgets` component gallery and design-system verifier |
| Dock `#2` / `wid=4` | `XU Code Editor` | `userprog/desktop/aqua_ux.xu` | Tiāngōng | **Forge** | 10-Token syntax highlighting, static checks, and `/bin/xu` execution |
| Dock `#3` / `wid=5` | `XU Browser` | `userprog/desktop/aqua_browser*.xu` | Guānlán | **Horizon** | Pure-`XU` multi-tab HTML5/CSS/JS/Wasm browser |
| Dock `#4` / `wid=2` | `Terminal (zsh)` | `userprog/desktop/aqua_ux.xu` | Lìngtái | **Prompt** | Ring 3 user-mode interactive terminal and POSIX / `XU` toolchain |
| Dock `#5` / `wid=3` | `Activity Monitor` | `userprog/desktop/aqua_ux.xu` | Guānxiàng | **Scope** | CPU/QoS, memory, and `WKdm` telemetry (includes `os_log` tab -> **Annals**) |
| Dock `#6` / `wid=1` | `About XUOS Studio` | `userprog/desktop/aqua_ux.xu` | Qìmíng | **Hallmark** | `XUOS` brand crest, hybrid kernel & system overview |
| Dock `#7` | `Time Machine (APFS Snapshots)` | `apfs.xu` / `aqua_wm.xu` | Sùguāng | **Epoch** | Historical state backup and rollback via `APFS` CoW snapshots |
| Dock `#8` | `Hardware Diagnostics (60/60)` | `scripts/verify_qemu.py` / `aqua_wm.xu` | Shìjīn | **Touchstone** | Entry point for the 60-subsystem hardware & microkernel self-test suite |
| Overlay (`Space`) | `Quick Look` | `userprog/desktop/aqua_ux.xu` | Lǎnwēi | **Glance** | Spacebar quick preview, text/code inspection, and instant edit |
| Overlay (`Cmd+Space`) | `Spotlight` | `userprog/desktop/aqua_ux.xu` | Zhúzhào | **Beacon** | Global search launcher (inline arithmetic evaluator -> **Abacus**) |
| Overlay | `Control Center` | `userprog/desktop/aqua_ux.xu` | Shūjī | **Helm** | Brightness, volume, light/dark theme, and quick system toggles |
| System Services / Chrome | `WindowServer` / `Dock` / `Trash` | `userprog/desktop/aqua_wm.xu` / `aqua_ux.xu` | Xuānchuāng / Bó'àn / Guīchén | **Lattice** / **Harbor** / **Cinder** | Window compositor, Dock, and `/tmp` trash/reclaim |
| Ring 0 Console | `Ring 0 Console` (`make gui-console`) | `gui.xu` | Pántái | **Bedrock** | Kernel-mode direct hardware console |

---

## 3. Complete OS Core Application Naming Matrix (96 Entries)

### 3.1 Desktop & System Core (16 Entries)

| No. | Functional Role | Pinyin | English Brand Name | Classical Source & Imagery | XUOS Status |
| :---: | :--- | :--- | :---: | :--- | :--- |
| **01** | File Manager (Finder) | Guīcáng | **Folio** | From *Rites of Zhou (Chun Guan)*, Zheng Xuan's commentary: "all things return and are stored within." Manages `XUOS HD`, `XuFS`, `APFS`, and `9P` volumes in order. | Built-in (`aqua_ux.xu`) |
| **02** | Quick Preview (Quick Look) | Lǎnwēi | **Glance** | From "perceiving the whole from subtle details": press Space to inspect files and 10-Token `.xu` syntax effortlessly. | Built-in (`aqua_ux.xu`) |
| **03** | Global Search & Launcher (Spotlight) | Zhúzhào | **Beacon** | From *Classic of Mountains and Seas* ("candle illuminating the obscure"): a single beam revealing apps, files, commands, and live math. | Built-in (`aqua_ux.xu`) |
| **04** | Control Center | Shūjī | **Helm** | From *I Ching (Xici I)* ("trigger of the pivot"): the hinge and crossbow sear that governs brightness, volume, theme, and system toggles at a touch. | Built-in (`aqua_ux.xu`) |
| **05** | System Settings | Guīdù | **Canon** | From *Book of Han* ("laws, regulations, and measures"): compasses for rules and rulers for measure, governing preferences, display, network, and policy. | P1 |
| **06** | About & System Info | Qìmíng | **Hallmark** | From *Book of Rites (Yueling)* ("inscribe the maker's name upon the vessel to verify sincerity"): displays kernel version, silicon, and hardware inventory. | Built-in (`aqua_ux.xu`) |
| **07** | Trash | Guīchén | **Cinder** | Paired with *Guicang* (Folio): discarded items return temporarily to dust, ready to be restored or purged cleanly. | Built-in (`aqua_ux.xu`) |
| **08** | Desktop & Window Compositor | Xuānchuāng | **Lattice** | From classical bright lattice windows (*Xiangji Xuan Zhi*): frames frosted multi-window compositing, resizing, and edge-snap tiling. | Built-in (`aqua_wm.xu`) |
| **09** | Dock | Bó'àn | **Harbor** | Literal mooring quay for vessels: pinned apps moor at the edge for instant launch, and minimized windows dock here. | Built-in (`aqua_wm.xu`) |
| **10** | App Launcher (Launchpad) | Xīngluó | **Mosaic** | From Ban Gu's *Western Metropolis Rhapsody* ("scattered like stars and arrayed like clouds"): full-grid app icon matrix. | P1 |
| **11** | Notification Center | Yánlíng | **Chime** | Eave wind-bell on classical timber roofs: silent in stillness, ringing softly only when events arrive. | P1 (`darwin_notify.xu` in kernel) |
| **12** | Mission Control / Workspaces | Dàguān | **Panorama** | From *I Ching (Guan)* and *Memorial to Yueyang Tower*: zooms out to survey all virtual desktops and active windows at once. | P1 |
| **13** | Wallpaper & Theme Studio | Jǐnpíng | **Tapestry** | Brocade folding screens in classical interiors (punning on screen/display): manages dynamic wallpapers, dark/light themes, and lock screens. | P1 (basic wallpaper switcher built-in) |
| **14** | Desktop Widgets | Fāngcùn | **Tile** | "A universe within a square inch": compact desktop cards for clock, weather, schedule, and system telemetry. | P2 |
| **15** | Focus / Do Not Disturb | Zhǐshuǐ | **Still** | From *Zhuangzi (De Chong Fu)* ("mirroring oneself in still water"): silences notification noise to protect deep-work flow. | P1 |
| **16** | System AI Agent / Copilot | Zhīxíng | **Sage** | From Wang Yangming's "Unity of Knowledge and Action": unifies natural-language understanding with cross-app tool execution. | P2 |

### 3.2 Office Suite & Productivity (18 Entries)

| No. | Functional Role | Pinyin | English Brand Name | Classical Source & Imagery | XUOS Status |
| :---: | :--- | :--- | :---: | :--- | :--- |
| **17** | Plain & Rich Text Editor (TextEdit) | Sùjiān | **Vellum** | Pure white rice-paper stationery echoing `VI_MANUAL.md`'s Titanium Rice Paper: fast, unadorned plain and rich text editor. | P1 |
| **18** | Notes | Zhájì | **Quill** | Classical scholarly reading notes jotted on wooden slips: quick capture for ideas, checklists, and snippets. | Partial (Finder `+ Note`) |
| **19** | Word Processor (Pages / Word) | Wénxīn | **Prose** | From Liu Xie's *Wenxin Diaolong* (*The Literary Mind and the Carving of Dragons*): formal long-form, official, and academic typesetting. | P2 |
| **20** | Spreadsheet (Numbers / Excel) | Jìbù | **Ledger** | From Han-Tang accounting ledgers (*Shangjibu*, *bù*): formulas, pivot analysis, and charts. | P2 |
| **21** | Presentation (Keynote / PPT) | Xùmù | **Deck** | Echoes *Xu*'s motif of opening a curtain/preface: visual storytelling and technical launch decks (forming the office trio with Prose and Ledger). | P2 |
| **22** | Infinite Whiteboard (Freeform) | Shāpán | **Board** | From Ma Yuan's Eastern Han sand-table modeling: infinite canvas for flowcharts, architecture sketches, sticky notes, and ideation. | P2 |
| **23** | Document & E-Book Reader (Preview / Books) | Zhǎnjuàn | **Scroll** | "Unfurling a scroll brings insight": immersive reader for PDF, Markdown, and e-books. | P1 |
| **24** | Calendar | Suìshí | **Almanac** | From *Rites of Zhou* and *Jingchu Suishiji*: unifies Gregorian, lunar, 24 solar terms, and scheduling. | P1 |
| **25** | Reminders & To-Do | Jiéshéng | **Knot** | From *I Ching (Xici II)* ("governing by knotted cords in antiquity"): major knots for big tasks, small knots for little ones—matching English "tie a knot to remember." | P1 |
| **26** | Clock & Timers | Rìguǐ | **Sundial** | Ancient solar shadow timepiece: world clocks, alarms, countdowns, and stopwatch (backed by `rtc.xu` and TSC). | P1 (`rtc.xu` in kernel) |
| **27** | Calculator | Suànchóu | **Abacus** | Pre-Qin through Song-Yuan decimal counting rods: standard, scientific, programmer base, and bitwise math. | Partial (Spotlight inline eval) |
| **28** | Contacts | Míngtiě | **Roster** | Classical calling cards (*tiě*): manages friends, colleagues, and digital vCards. | P2 |
| **29** | Dictionary & Etymology | Shuōwén | **Lexicon** | From Xu Shen's *Shuowen Jiezi*: definitions, character origins, and terminology lookup echoing `XU`'s oracle-bone heritage. | P2 |
| **30** | Multi-Language Translator | Tōngyì | **Lingua** | From Ming-Qing court interpreter bureaus: real-time selection, document, and conversation translation. | P2 |
| **31** | Clipboard Manager | Shíyí | **Clip** | Classical term for "gathering what might easily be lost": retains and searches copied text, code, and images. | P1 |
| **32** | Scanner & OCR | Zhàolù | **Scan** | Captures paper documents and transcribes them accurately into editable text and PDFs. | P2 |
| **33** | Print Center | Huózì | **Press** | From Bi Sheng's Northern Song movable type (*Dream Pool Essays*): manages print queues, page layout preview, and publishing output. | P1 |
| **34** | Shortcuts & Automation | Xúnxù | **Cascade** | From Zhu Xi ("advancing in due order"): visual step-by-step cross-app automation workflows echoing `XU`'s ordered philosophy. | P2 |

### 3.3 Network, Communication & Continuity (11 Entries)

| No. | Functional Role | Pinyin | English Brand Name | Classical Source & Imagery | XUOS Status |
| :---: | :--- | :--- | :---: | :--- | :--- |
| **35** | Web Browser (XU Browser) | Guānlán | **Horizon** | From *Mencius* ("watch the surging waves") and *Wenxin Diaolong*: connects directly to the pure-Xu `aqua_browser` engine. | Built-in (`aqua_browser*.xu`) |
| **36** | Mail | Hóngyàn | **Courier** | From *Book of Han* ("wild goose bearing a letter"): dignified, reliable asynchronous correspondence and attachments. | P1 |
| **37** | Messages | Língxī | **Echo** | From Li Shangyin ("hearts linked by a single thread of *Lingxi*"): low-latency chat, groups, and E2E encrypted messaging. | P2 |
| **38** | Video & Audio Meetings (FaceTime) | Rúwù | **Meet** | From classical epistolary greeting ("seeing words as if meeting face-to-face", *wù*): HD audio/video calls and conferencing. | P2 |
| **39** | Proximity & Host Transfer (AirDrop / 9P Share) | Yìchuán | **Relay** | Ancient imperial courier-station relay (`yì chuán`): covers LAN proximity transfers and `VirtIO-9P` host sharing. | Partial (`v9p.xu`) |
| **40** | Download Manager | Qīngzhōu | **Fetch** | From Li Bai ("the light skiff has already passed ten thousand ranges"): multi-threaded downloads, resume, and checksum verification. | P1 |
| **41** | Network Utility & Diagnostics | Jīnliáng | **Bridge** | From *Shishuo Xinyu* ("truly a ford and bridge"): manages NICs, DNS, DHCP, routing, and connectivity probes. | P1 (`net.xu` in kernel) |
| **42** | Remote Desktop (VNC / RDP) | Línjìng | **Portal** | "As if present on site": remote control of distant desktops and headless servers over VNC/RDP/SSH tunnels. | P1 |
| **43** | Cloud Drive & Sync | Yúngé | **Loft** | Cloud-reaching library pavilion echoing imperial Tianlu/Wenyuan pavilions: encrypted cloud storage and multi-device sync. | P2 |
| **44** | Phone Mirroring & Continuity | Tóngzhōu | **Link** | From *The Art of War* ("crossing the river in the same boat"): screen mirroring, clipboard handoff, and notification continuity. | P2 |
| **45** | News & RSS Reader | Dǐbào | **Gazette** | Tang-Song-Ming official court bulletins (*dǐ*), the world's earliest newspapers: clean RSS feeds and technical digests. | P2 |

### 3.4 Developer, Virtualization & Engineering (12 Entries)

| No. | Functional Role | Pinyin | English Brand Name | Classical Source & Imagery | XUOS Status |
| :---: | :--- | :--- | :---: | :--- | :--- |
| **46** | User-Mode Terminal (Terminal / zsh) | Lìngtái | **Prompt** | Elevated terrace from which commands are issued: POSIX/zsh interactive shell and `/bin/xu` toolchain. | Built-in (`aqua_ux.xu`) |
| **47** | Ring 0 Kernel Console | Pántái | **Bedrock** | Paired with user-mode *Lingtai* (Prompt), echoing `XU`'s "Rock-Solid" pillar: bare-metal emergency console wired directly to hardware. | Built-in (`gui.xu`) |
| **48** | Code Editor / Native IDE | Tiāngōng | **Forge** | From Song Yingxing's *Tiangong Kaiwu*: unified 10-Token syntax highlighting, static checking, compilation, and native execution. | Built-in (`aqua_ux.xu`) |
| **49** | UI Component & Design Studio (XUUI Studio) | Yíngzào | **Atelier** | From Li Jie's Song Dynasty *Yingzao Fashi*—China's modular architectural standard, isomorphic to a modern UI Design System (`#ui/widgets`). | Built-in (`desktop/main.xu`) |
| **50** | App Store & Package Hub (XUPKG) | Jùzhēn | **Bazaar** | From the Qing Imperial *Wuyingdian Juzhen* movable-type editions: curates verified apps and `XUPKG` extensions for safe one-click install. | P1 |
| **51** | Font Book | Bēilín | **Foundry** | From the Stele Forest of Chang'an: previews, validates, and manages CJK, Latin, monospace, and icon font stacks. | P1 (4 font stacks built-in) |
| **52** | Digital Color Meter | Cǎisè | **Pigment** | From *Book of Documents* ("applying five pigments in five colors"): samples screen colors, WCAG contrast, and `XU` dual-mode palettes. | P2 |
| **53** | Version Control & Flow Review (Git & `XUFLOW`) | Jiàokān | **Collate** | From Han-Tang textual collation (*jiào*): visual branch diffs, code annotations, and `XUFLOW` lifecycle graph review. | P1 |
| **54** | VM & Container Manager | Hútiān | **Vessel** | From *Book of the Later Han* ("a whole world inside a gourd"): spins up full virtual machines and lightweight container sandboxes. | P2 |
| **55** | Profiler & Memory Tracer (Instruments) | Qiūháo | **Probe** | From *Mencius* ("sight keen enough to discern the tip of an autumn hair"): CPU flamegraphs, Zero-GC `XU` lifetimes, and microsecond frame profiling. | P2 |
| **56** | Database & `XUN` Studio | Cèfǔ | **Schema** | From *Tale of King Mu* ("the royal repository of bamboo registers"): queries and inspects SQL, KV, and `XUN` structured data. | P2 |
| **57** | API & Packet Inspector | Hòufēng | **Wire** | From Zhang Heng's *Houfeng Didongyi* seismoscope detecting subtle tremors: HTTP/TLS/TCP packet capture and API debugging. | P2 |

### 3.5 System Admin, Security, Privacy & Hardware (16 Entries)

| No. | Functional Role | Pinyin | English Brand Name | Classical Source & Imagery | XUOS Status |
| :---: | :--- | :--- | :---: | :--- | :--- |
| **58** | Activity Monitor | Guānxiàng | **Scope** | From *I Ching* ("looking up to observe celestial phenomena"): live telemetry for CPU, multi-core QoS, memory pressure, and `WKdm` compression. | Built-in (`aqua_ux.xu`) |
| **59** | Unified Log Console (`os_log`) | Shílù | **Annals** | From chronological court chronicles (*Veritable Records*): searches and filters structured kernel/user `/proc/oslog` event streams. | Partial (`oslog.xu` / Scope tab) |
| **60** | Snapshots & Recovery (Time Machine / APFS) | Sùguāng | **Epoch** | "Tracing back the stream of light": drives `apfs.xu` O(1) CoW snapshots and one-click rollback. | Built-in (`apfs.xu` / Dock #7) |
| **61** | Hardware & Subsystem Diagnostics (60/60) | Shìjīn | **Touchstone** | Ancient assaying stone for testing gold/jade purity (exact semantic match in both languages): runs `XUOS`'s 60 hardware & microkernel self-tests. | Built-in (Dock #8 / 60-test suite) |
| **62** | Disk Utility | Fǔkù | **Reserve** | Ancient state treasury for archives and stores: manages NVMe/AHCI/VirtIO block devices, partitions, and `APFS`/`XuFS`/`FAT32`/`ext2` volumes. | P1 (storage drivers in kernel) |
| **63** | Keychain & Passwords | Mìxiá | **Vault** | Tightly sealed treasure casket: encrypted custody for login credentials, SSH keys, TLS root CAs, and passkeys. | P1 |
| **64** | CodeSign & Seatbelt Security Center | Fújié | **Signet** | From *Mencius* ("matching like the two halves of a tally"): SHA-256 signature verification and Seatbelt MAC sandbox enforcement. | P1 (`codesign`/`sandbox` in kernel) |
| **65** | Firewall & Traffic Guard | Chóngguān | **Rampart** | Layered frontier passes (*chóng*): inspects inbound/outbound traffic, blocks hostile connections, and enforces per-app network rules. | P1 |
| **66** | Privacy & Permissions Audit | Shèndú | **Shield** | From *Doctrine of the Mean* ("watchfulness in solitude"): audits and revokes mic, camera, file, and location capabilities. | P1 |
| **67** | Service & Cron Manager | Gēnglòu | **Watch** | Ancient clepsydra night-watch timekeeping (*gēng*): manages `launchd` background daemons and periodic Cron jobs. | P1 (`launchd.xu` in kernel) |
| **68** | Power & Battery Manager | Xīnhuǒ | **Ember** | From *Zhuangzi* ("the fire passes from faggot to faggot"): governs energy profiles, battery health, sleep/wake, and power telemetry. | P1 |
| **69** | Bluetooth & Peripherals | Héqì | **Pair** | From ancient matching tallies and contracts: pairs and configures keyboards, mice, trackpads, audio devices, gamepads, and external displays. | P1 |
| **70** | Archive Utility | Jǐnnáng | **Bundle** | Compact brocade pouch: packs scattered files into zip/tar/zstd archives and unpacks them cleanly. | P1 |
| **71** | Installer, Update & Recovery | Dǐngxīn | **Renew** | From *I Ching* ("casting off the old and establishing the new"): handles OS installation, incremental updates, and recovery. | P1 |
| **72** | Migration Assistant | Qiáoqiān | **Ferry** | From *Classic of Poetry* ("moving to lofty trees"): losslessly migrates files, accounts, and settings from older or foreign systems. | P2 |
| **73** | Users & Family Center | Méntíng | **Hearth** | Classical term for household courtyard: manages multi-user accounts, authentication, guest sessions, and parental controls. | P1 |

### 3.6 Media, Photography & Creation (11 Entries)

| No. | Functional Role | Pinyin | English Brand Name | Classical Source & Imagery | XUOS Status |
| :---: | :--- | :--- | :---: | :--- | :--- |
| **74** | Photos | Shíyǐng | **Gallery** | "Gathering fleeting light and shadow": organizes still images by time, place, and album (forming the visual trilogy with Reel and Snap). | P1 |
| **75** | Image Viewer | Chéngjìng | **Prism** | Crystal-clear mirror presenting faithful imagery: lightweight fast image viewer, zoom inspector, and basic crop/tone adjustments. | P1 |
| **76** | Camera / Photo Booth | Liúzhēn | **Lens** | Classical term for photographic portraiture ("preserving truth"): photo capture, video recording, and ID portraits. | P1 |
| **77** | Music | Xiángē | **Aria** | From *Analects* ("hearing strings and song"): lossless local music playback and library management. | P1 |
| **78** | Video Player | Liúyǐng | **Reel** | "Flowing light and shadow" (motion picture): high-frame-rate local and network video decoding (paired with the `xum` media engine). | P1 |
| **79** | Video Editor (iMovie) | Cáiyún | **Splice** | From poetic "tailoring clouds and trimming the moon": timeline editing, transitions, subtitles, and audio track mixing (paired with Reel). | P2 |
| **80** | Audio Studio & Mixer | Lǜlǚ | **Chord** | From *Book of Han* twelve musical pitch standards: multitrack audio editing, EQ, MIDI composition, and system audio routing. | P2 |
| **81** | Voice Memos / Recorder | Liúshēng | **Tape** | Classical term for sound recording ("preserving voice"): captures voice notes, meeting minutes, and field samples. | P1 |
| **82** | Podcasts & Audiobooks | Qīngtán | **Salon** | From Wei-Jin intellectual dialogues ("pure conversation"): technical podcasts, interviews, and audiobooks. | P2 |
| **83** | Screenshot & Recorder | Tàyǐng | **Snap** | From epigraphic rubbing (*tà*, not *tuò*) capturing stele inscriptions faithfully: static screenshots and dynamic screen recording. | P1 |
| **84** | Paint & Vector Sketch | Dānqīng | **Canvas** | Classical painting term—cinnabar red (*dan*) and azurite blue (*qing*), echoing `XU`'s Cinnabar Red + Sky Cyan palette: sketching and vector markup. | P1 |

### 3.7 Daily Life, IoT & Personal (12 Entries)

| No. | Functional Role | Pinyin | English Brand Name | Classical Source & Imagery | XUOS Status |
| :---: | :--- | :--- | :---: | :--- | :--- |
| **85** | Weather | Qíngyǔ | **Skies** | From Su Shi ("neither storm nor clear sky matters"): live weather, air quality, forecasts, and solar terms. | P1 |
| **86** | Maps & Navigation | Yútú | **Atlas** | Classical formal term for geographic maps (e.g., *Kunyu Wanguo Quantu*): map browsing, routing, and exploration. | P2 |
| **87** | Compass & Measure | Sīnán | **Compass** | From *Han Feizi* (Warring States magnetic *Sinan*): bearing, spirit level, and spatial measurement. | P2 |
| **88** | Input Method Engine | Luòmò | **Stroke** | "Ink falling from each keystroke"; English *Stroke* carries both calligraphic stroke and keystroke: CJK and multilingual IME (backed by `cjk.ttf`). | P1 (`cjk.ttf` built-in) |
| **89** | Accessibility Center | Wú'ài | **Ease** | "Unobstructed and effortless": manages high contrast, screen reader, zoom, keyboard navigation, and reduced motion. | P1 |
| **90** | Help & Manual | Wènjīn | **Guide** | From *Analects* and *Peach Blossom Spring* ("asking the way to the ford"): built-in shortcut cheat sheet, docs, and `XUDOCS` entry. | P1 |
| **91** | Smart Home / IoT Hub | Ānjū | **Abode** | From *Laozi* ("dwelling in peace"): controls lighting, climate, security, and `xuesp` (ESP32 Wi-Fi/BLE/MQTT) hardware nodes. | P2 |
| **92** | Game Center / Arcade | Lèyóu | **Arcade** | From Tang Chang'an's pleasure terrace *Leyouyuan* (*lè*): native game library, achievements, and `nexus` / `xuplay` lobbies. | P2 |
| **93** | Screen Time & Wellbeing | Tiáoxī | **Balance** | From classical breath/mind regulation (*tiáo*): tracks screen time, eye-comfort color temperature, and break reminders. | P2 |
| **94** | Stocks & Finance | Huòzhí | **Ticker** | From Sima Qian's *Records of the Grand Historian* ("Biographies of Moneymakers", *zhí*): equities, FX, commodities, and macro dashboards. | P2 |
| **95** | Personal Journal | Zhāomù | **Diary** | "Morning and evening reflections" (*zhāo*): daily notes, rich entries, and annual memory reviews. | P2 |
| **96** | Feedback Assistant | Jiànyán | **Voice** | From classical remonstrance ("offering forthright counsel"): one-click bug reports with diagnostic logs and community suggestions. | P1 |

---

## 4. Kernel & System Service Cultural Codenames (Architecture Appendix · 10 Entries)

To create a unified cultural narrative across documentation, system overviews, and diagnostic reports between kernel subsystems and desktop apps, 10 architectural codenames are assigned to core `xuos` kernel modules (disjoint from all 96 app names):

| No. | Kernel / Low-Level Module (`xuos` source) | Pinyin | English Codename | Cultural Imagery & Architectural Mapping |
| :---: | :--- | :--- | :---: | :--- |
| **01** | XUOS Hybrid Microkernel (`main.xu` / 60 subsystems) | Xuánshū | **Core** | From *Tao Te Ching* ("mystery upon mystery") and central pivot: governs the 60 hardware verification subsystems. |
| **02** | PID-1 Service Orchestrator (`launchd.xu`) | Sīchén | **Herald** | Dawn herald announcing the start of day: bootstraps system daemons and on-demand lazy activation. |
| **03** | Zero-Copy IPC (`mach.xu`) | Língqú | **Conduit** | Named after the Qin Dynasty Lingqu Canal linking the Xiang and Li rivers: capability ports and 4 KiB CoW zero-copy message channels. |
| **04** | QoS Concurrent Scheduler (`gcd.xu`) | Jiédù | **Marshal** | From ancient military commissioners (*Jiedushi*): governs 4-tier QoS priorities and dual-core SMP parallel dispatch. |
| **05** | Memory Compression Engine (`vm_compress.xu` WKdm) | Xūmí | **Fold** | "Mount Sumeru holding a mustard seed": losslessly compresses `16 KiB` pages down within `4 KiB`. |
| **06** | Filesystem Layer (`apfs.xu` / `fs.xu`) | Qīngjiǎn | **Codex** | Fire-cured green bamboo slips enduring without decay: Fletcher-64 / CRC32C checksums and CoW B-trees. |
| **07** | Device Driver Registry Tree (`iokit.xu`) | Bǎiqì | **Registry** | Unifies ACPI, PCI, NVMe, AHCI, VirtIO, and USB xHCI hardware trees and driver matching. |
| **08** | Kernel Hardening & Security (`harden.xu` / `sandbox.xu` / `codesign.xu`) | Jīntāng | **Bastion** | "Moats of boiling water and walls of metal": carries `W^X`, SMEP/SMAP, PKE, SHA-256 verification, and Seatbelt MAC sandboxing. |
| **09** | Zero-Syscall Shared Page & Notify (`commpage.xu` / `darwin_notify.xu`) | Xīnyìn | **Pulse** | Silent mutual understanding without trapping into kernel: zero-overhead user-mode reads of high-res timestamps and state generations. |
| **10** | Dual ABI Execution Layer (`exec_vfs.xu` ELF64 + Mach-O) | Shuāngbì | **TwinABI** | Twin jade discs within one kernel: native concurrent Linux ELF64 and macOS Mach-O execution with instant hot switching. |

---

## 5. Paired Motifs & Naming Families

This naming system uses deliberate semantic pairs and families so the entire OS feels crafted by a single hand. Future modules should extend these morphological patterns:

| Family Group | Member Mapping | Semantic Relationship |
| :--- | :--- | :--- |
| ***Xu* Lineage Twins** | **Xùmù (Deck)** · **Xúnxù (Cascade)** | Directly echo *Xu*'s core imagery of opening presentation and ordered automation. |
| **File Lifecycle Pair** | **Guīcáng (Folio)** <-> **Guīchén (Cinder)** | Files are gathered and preserved in the filesystem; discarded items return to dust. |
| **Dual-Mode Consoles** | **Lìngtái (Prompt)** <-> **Pántái (Bedrock)** | Share the "terrace" (*Tai*) root: user-mode command terrace (Prompt) vs kernel-mode bedrock hardware terrace (Bedrock). |
| **Creation Twin Crafts** | **Tiāngōng (Forge)** <-> **Yíngzào (Atelier)** | *Tiangong Kaiwu* governs logic and code forging; *Yingzao Fashi* governs modular UI design and component exhibition. |
| **Office Literary Trio** | **Wénxīn (Prose)** · **Jìbù (Ledger)** · **Xùmù (Deck)** | Long-form writing, numerical ledgers, and visual presentations. |
| **Maritime & Harbor Fleet** | **Guānlán (Horizon)** · **Qīngzhōu (Fetch)** · **Tóngzhōu (Link)** · **Bó'àn (Harbor)** | Connects web browsing, downloads, continuity, and mooring in the Dock via maritime imagery. |
| **Visual & Imaging Chain** | **Liúzhēn (Lens)** · **Shíyǐng (Gallery)** · **Chéngjìng (Prism)** · **Liúyǐng (Reel)** · **Cáiyún (Splice)** · **Tàyǐng (Snap)** | Full pipeline across capture, curation, viewing, playback, editing, and screenshots/recording. |
| **Acoustic & Musical Suite** | **Xiángē (Aria)** · **Lǜlǚ (Chord)** · **Liúshēng (Tape)** · **Qīngtán (Salon)** | Music playback, studio mixing, voice recording, and podcasts. |
| **Bronze & Tally Security Quintet** | **Qìmíng (Hallmark)** · **Shìjīn (Touchstone)** · **Fújié (Signet)** · **Chóngguān (Rampart)** · **Shèndú (Shield)** | Echoes `XU`'s bronze-and-stone DNA: inscription (identity), assay (diagnostics), tally (code signing), rampart (firewall), and shield (privacy). |

---

## 6. UI Presentation, i18n & Engineering Rules

### 6.1 Multi-Context Copy Format

To balance cultural identity with zero learning curve, UI copy follows a "concise first, labeled when helpful" rule across surfaces:

1. **Top Menu Bar**: Shows only the minimal two-character Chinese name (`zh-CN`) or single-word English brand name (`en-US`), keeping menus crisp.
   - English: `XU` · **`Folio`** · `File` · `Edit` · `View` · `Go` · `Window` · `Help`
2. **Dock Tooltip**: Uses the unified "`<BrandName>` · `<Generic Role>`" pattern so first-time users immediately recognize every icon.
   - English examples: `Folio · Files`, `Forge · Code Editor`, `Horizon · Web Browser`, `Prompt · Terminal`, `Scope · Activity Monitor`, `Sage · Assistant`
3. **About Window, Splash Screen & Spotlight**: Displays the full brand pairing or functional subtitle.
   - Examples: `XUOS`, `XUOS Forge`, `XUOS Horizon`, `XUOS Atelier`, `XUOS Prose`

### 6.2 Identifiers & CLI Commands

1. **Bundle Identifier Convention**: System services and native apps uniformly use `org.xulang.<english_lowercase>` (all-lowercase English brand name) for clean compatibility across scripts, logs, and build tools:
   - Core & Office: `org.xulang.folio` (Guīcáng), `org.xulang.glance` (Lǎnwēi), `org.xulang.beacon` (Zhúzhào), `org.xulang.helm` (Shūjī), `org.xulang.prose` (Wénxīn), `org.xulang.ledger` (Jìbù), `org.xulang.deck` (Xùmù), `org.xulang.sage` (Zhīxíng)
   - Developer & Security: `org.xulang.forge` (Tiāngōng), `org.xulang.atelier` (Yíngzào), `org.xulang.collate` (Jiàokān), `org.xulang.horizon` (Guānlán), `org.xulang.prompt` (Lìngtái), `org.xulang.scope` (Guānxiàng), `org.xulang.bedrock` (Pántái), `org.xulang.rampart` (Chóngguān), `org.xulang.shield` (Shèndú)
   - Pinyin is reserved for Chinese brand introductions, press materials, and pronunciation guides—never used directly as code package names or binary filenames.
2. **CLI & POSIX Compatibility Commands**: Developer muscle-memory commands (`xu`, `xuedit`, `browser`, `log`, `launchctl`, `ls`, `cat`, `df`, `ps`, `top`) remain intact in the terminal and must never be replaced with literary aliases.

### 6.3 Pronunciation Reference Table (Pinyin)

| English Name | Canonical Pinyin | Pronunciation Note |
| :--- | :--- | :--- |
| **Snap** | `Tàyǐng` | First syllable pronounced *tà* (as in epigraphic rubbing, not *tuò*). |
| **Roster** | `Míngtiě` | Second syllable pronounced *tiě* (as in calling card, not *tiē* or *tiè*). |
| **Relay** | `Yìchuán` | Ancient imperial relay courier, pronounced *yì chuán* (not *zhuàn*). |
| **Sundial** | `Rìguǐ` | Second syllable pronounced *guǐ*, ancient shadow timepiece. |
| **Quill** | `Zhájì` | First syllable pronounced *zhá*, wooden writing slip / reading note. |
| **Ledger** | `Jìbù` | Second syllable pronounced *bù*, classical account register (not *bó*). |
| **Meet** | `Rúwù` | Second syllable pronounced *wù*, face-to-face meeting. |
| **Gazette** | `Dǐbào` | First syllable pronounced *dǐ*, capital residence bulletin. |
| **Collate** | `Jiàokān` | First syllable pronounced *jiào* (textual collation, not *xiào*). |
| **Rampart** | `Chóngguān` | First syllable pronounced *chóng* (layered frontier passes, not *zhòng*). |
| **Watch** | `Gēnglòu` | First syllable pronounced *gēng* (night-watch time division, not *gèng*). |
| **Arcade** | `Lèyóu` | First syllable pronounced *lè* (joyful excursion, not *yuè*). |
| **Balance** | `Tiáoxī` | First syllable pronounced *tiáo* (harmonizing breath, not *diào*). |
| **Ticker** | `Huòzhí` | Second syllable pronounced *zhí*, commerce and enterprise. |
| **Diary** | `Zhāomù` | First syllable pronounced *zhāo* (morning, not *cháo*). |

### 6.4 Admission Checklist for New Applications

Any new core application added to `xuos` must pass all five naming review criteria simultaneously:

1. **Length & Script**: Two-character modern standard Chinese name free of obscure or variant characters.
2. **Heritage & Intuition**: Grounded in verifiable classical literature or institutional imagery that intuitively signals its system function, checked for undesirable homophones.
3. **English Equivalent**: Paired with a single common capitalized English noun matching the Chinese imagery and easy to remember.
4. **Global Uniqueness**: Must not collide in Chinese name, English name, or homophony with any of the existing **96 core applications** or **10 kernel codenames** (**106 entries** total).
5. **Contract Synchronization**: New applications must synchronously update this specification's tables and assign a matching Bundle ID (`org.xulang.<name>`).
