<p align="center">
  <img src="assets/cover.png" alt="007 First Light — Stealth HUD, 3D Collectible Radar & GPS Guide" width="100%" />
</p>

<h1 align="center">007 First Light — Stealth HUD, 3D Collectible Radar &amp; GPS Guide (StealthHUD)</h1>

<p align="center">
  <strong>100% Read-Only • Achievement Safe • Campaign &amp; TacSim • Zero FPS Impact</strong><br/>
  Tested on Steam PC <code>v1.4.1.0</code> • Built with <a href="https://github.com/OrfeasZ/ZKntSDK">ZKntSDK</a> • GNU GPLv3<br/>
  <a href="https://www.nexusmods.com/007firstlight/mods/276"><strong>Download on Nexus Mods</strong></a> • <a href="https://github.com/April142521/007FirstLight-StealthHUD/releases"><strong>GitHub Releases</strong></a>
</p>

---

## Overview

**StealthHUD** is a lightweight, strictly **read-only** runtime overlay mod for IO Interactive's ***007 First Light*** (*007：初露锋芒*). It combines three quality-of-life tools into a single plugin without modifying gameplay mechanics, stats, AI, or save files:

### 1. Real-Time Stealth / Unseen Status Indicator (`F7`)
- **Green (`UNSEEN`)**: Clean stealth run so far.
- **Amber (`TRESPASSING` / `RESTRICTED` / `BLUFFING` / `CONFRONTATION`)**: Live warning state with confrontation escalation bar.
- **Red (`COMPROMISED` / `IN COMBAT` / `MANHUNT`)**: Latches immediately with the exact trigger reason and run timestamp (e.g. `Entered Combat @ 01:07`) so you know right away whether to reload a checkpoint.
- Automatically detects **Campaign** vs. **TacSim (Operations / Escalations)** and resets on checkpoint reload or mission transition.
- Defaults to the **top-right** corner (never covering vanilla top-left mission objectives) and automatically hides in the **Main Menu**, **Pause / Collectibles Journal**, and **letterboxed cutscenes**.

### 2. 3D On-Screen Collectible Radar (`F6`)
- Projects live 3D screen-space markers with distance (meters), a subtle vertical locator stem when close (`<35m`), and off-screen directional edge arrows (`<=60m`).
- Color-coded for all **5 collectible categories** across the full 92-item game catalog:
  - **Playing Cards** — Gold
  - **Intel (MI6 Files)** — Cyan
  - **Mementos** — Violet
  - **Postcards** — Coral Orange
  - **Legacy Items** — Emerald
- Full nested template/aspect scene traversal (`(factory, entity)` expansion), `ZUIPromptAspectBase` / `ZInspectObjectAspect` anchor indexing (`m_promptPosition`, `m_inspectAnchor`, `m_uiProvider`), and multi-level `STemplateEntityBlueprint` pin-graph tracing so standard pickups, inspect-only collectibles, and items inside closed safes/containers are all detected with exact 3D coordinates.
- **Auto-hides immediately upon pickup** (`ZCLIsCollectibleUnlocked` + `ZInteractionUIProvider_Collectible::m_hasInteracted`) and skips already-collected items on your profile.
- **Zero FPS impact during gameplay**: full-scene entity indexing runs only on checkpoint transitions or new area brick streaming.
- Displays a live counter directly on the HUD pill (`Collectibles: X nearby / Y loaded`).

### 3. Optional 3D GPS Guide Path (`F8` Toggle — Default OFF | `F9` Cycle Target)
- Reads the engine's live **NavPower NavMesh** tiles, dynamic physical obstacles (`ZPFObstacleManager`), and live **`ZDoorEntity` lock/disabled states** to compute real multi-floor walking routes up staircases, across landings, and **around locked doors** whenever an open route exists.
- **Disabled by default** so your screen stays uncluttered unless you want navigation assistance; press **`F8`** anytime to toggle it on or off (persisted in `StealthHUD.ini`).
- Renders a sleek color-matched holographic 3D trail with animated directional chevrons, exact staircase/floor elevation hugging, **local-floor focus fade** (keeps distant/other-floor turns from cluttering foreground views under DLSS/FSR), and a pulsing floor destination ring.
- Press **`F9`** to cycle across remaining collectibles on the map (or manually click **`Guide`** on any collectible in the `~` settings menu).
- Displays live walking distance & index on the HUD pill (e.g. `Route [1/2]: MEMENTO 8m walk`), and when every path requires passing a locked door, stops cleanly in front of the locked door with an amber ring, amber dashed preview beyond the door, and `(locked door)` indicator.

---

## Screenshots

| 3D GPS Guide Path, Restricted HUD & Collectible Markers (v1.1.0) | Gameplay HUD & Off-Screen Arrow |
| :---: | :---: |
| ![3D GPS Guide Path](assets/gps_guide.png) | ![Gameplay HUD](assets/gameplay.png) |

| 3D Collectible Markers | Stealth & Radar Settings (`~`) |
| :---: | :---: |
| ![3D Markers](assets/markers.png) | ![Radar Settings](assets/settings_radar.png) |

---

## Installation

Download the latest release from **[Nexus Mods](https://www.nexusmods.com/007firstlight/mods/276)** or **[GitHub Releases](https://github.com/April142521/007FirstLight-StealthHUD/releases)**:

### Option A: Standalone Package (Recommended)
1. Download **`StealthHUD-v1.3.0-Standalone.zip`** (minimal runtime only — **no `Cheats.dll`** bundled).
2. Extract it directly into your game root directory (e.g. `...\steamapps\common\007 First Light\`), confirming these files are placed inside `Retail\`:
   - `Retail\dinput8.dll`
   - `Retail\ZKntSdk.dll`
   - `Retail\ResourceLib_KNT.dll`
   - `Retail\mods.ini`
   - `Retail\mods\StealthHUD.dll`
3. Launch the game normally via Steam.

### Option B: Plugin-Only Package (For existing ZKntSDK users)
1. Download **`StealthHUD-v1.3.0-PluginOnly.zip`**.
2. Copy `Retail\mods\StealthHUD.dll` into `<GameRoot>\Retail\mods\`.
3. Add `[StealthHUD]` to `<GameRoot>\Retail\mods.ini` (UTF-8 without BOM).

### Uninstallation
Delete `Retail\dinput8.dll` (and optionally `ZKntSdk.dll`, `ResourceLib_KNT.dll`, `mods\StealthHUD.dll`, `mods.ini`) to restore a completely vanilla installation. Save files are never touched.

---

## Hotkeys & In-Game Settings

| Key | Action |
| :--- | :--- |
| **`~`** (Physical key below `Esc` / left of `1`) | Open ZKntSDK top bar → click **`STEALTH & RADAR`** to customize position, scale, opacity, ranges, category filters, cutscene auto-hide, and 3D GPS Guide options |
| **`F6`** | Quick-toggle 3D Collectible Radar |
| **`F7`** | Quick-toggle Stealth Status HUD |
| **`F8`** | Quick-toggle Optional 3D GPS Guide Path (**default OFF**) |
| **`F9`** | Cycle 3D GPS target to the next remaining collectible |

All settings persist automatically in `Retail\mods\StealthHUD.ini`.

---

## Building from Source

This plugin builds inside [OrfeasZ/ZKntSDK](https://github.com/OrfeasZ/ZKntSDK) (tested on PR #7 commit `437fbab` for *007 First Light* v1.4.1.0):

1. Clone `ZKntSDK` and check out a v1.4.1.0-compatible commit (e.g. PR #7 `437fbab`).
2. Copy `Mods/StealthHUD/` from this repository into `ZKntSDK/Mods/StealthHUD/`.
3. Apply the v1.4.1.0 struct layout & CMake patch:
   ```bash
   git -C ZKntSDK apply /path/to/patches/zkntsdk-v1.4.1.patch
   ```
   *(Fixes `ZKntCheckpointEntity` missing `ITEntityRefValue<ZKntCheckpointEntity>` base at `+0xF0` and `sizeof(SKntMissionData) == 0x1E8` in v1.4.1.0, and registers `Mods/StealthHUD` in CMake.)*
4. Configure and build with Visual Studio (x64) + CMake + Ninja + vcpkg:
   ```bash
   cmake --preset x64-Release-Windows
   cmake --build _build/x64-Release-Windows --target StealthHUD
   ```

---

## 简体中文说明

**007：初露锋芒 — 潜行状态指示灯、3D 全收集雷达 & 可选 3D 导航引路线（严格只读 / 不影响成就）**

- **潜行状态指示灯（`F7` 开关）**：默认右上角不遮挡原版任务目标；绿灯 `UNSEEN` / 黄灯 `TRESPASSING`、`RESTRICTED`、`BLUFFING` / 红灯 `COMPROMISED`、`IN COMBAT`（锁定触发原因与时间戳）；支持剧情战役与战术模拟（TacSim）；读档自动重置，主菜单、暂停界面与带黑边过场动画自动隐藏。
- **3D 全收集雷达（`F6` 开关）**：支持全部 5 类 92 项收集品（卡牌 / 情报 / 纪念品 / 明信片 / 遗物），实时显示距离与屏幕边缘方向箭头；拾取瞬间自动隐藏，已收集物品自动过滤，正常游玩零帧率损耗。
- **可选 3D 导航引路线（`F8` 开关，默认关闭 | `F9` 切换下一个收集品）**：直接读取引擎实时 NavMesh 与动态障碍物，自动规划跨楼层、上下楼梯与绕行锁门路线，配有流动箭头与终点脉冲光环；默认关闭保持画面清爽，迷路时随时按 `F8` 开启、按 `F9` 一键切换目标收集品。
- **安装**：在 [Nexus Mods](https://www.nexusmods.com/007firstlight/mods/276) 或 [GitHub Releases](https://github.com/April142521/007FirstLight-StealthHUD/releases) 下载 `Standalone` 整合包，直接解压到游戏根目录（确保 `dinput8.dll` 等文件位于 `Retail\` 下）即可，按 `~` 键打开顶部栏点击 `STEALTH & RADAR` 自定义所有选项。

---

## Credits & License

- Built on **[ZKntSDK](https://github.com/OrfeasZ/ZKntSDK)** by **Orfeas Zafeiris**.
- Licensed under the **GNU General Public License v3.0** — see [LICENSE](LICENSE).
