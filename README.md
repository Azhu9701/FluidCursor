# FluidCursor

[![Build Windows x64](https://github.com/lyfiiu/FluidCursor/actions/workflows/build.yml/badge.svg)](https://github.com/lyfiiu/FluidCursor/actions/workflows/build.yml)
[![Release](https://img.shields.io/github/v/release/lyfiiu/FluidCursor)](https://github.com/lyfiiu/FluidCursor/releases/latest)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

轻量、极致丝滑的 Windows 动态变形指针与流光拖尾桌面工具 — **快速移动时箭头顺滑融进流线拖尾，停下来再自然舒展恢复为箭头**。

A lightweight, GPU-accelerated Windows desktop cursor overlay built with native **C++20 + Direct3D 11 + DirectComposition + HLSL 2D SDF**. Your rounded dart pointer seamlessly melts into a sleek tapered comet trail during fast motion and smoothly blooms back into a crisp arrow when you stop.

![FluidCursor Morph & Theme Preview](preview.png)

> 预览图由内置 GPU 着色器在 4K 150% DPI 下直接渲染生成：依次展示 **极简雾白 × Skydive 圆角箭头 × 彗星流光**、**冰蓝清透 × 经典带柄箭头 × 霓虹丝带**、**自定义 HEX 霓虹粉 × osu! 圆环准星 × 光点尾迹**、**墨曜暗灰 × 极简光点** 以及 **流体虹彩涡流** 的速度变形全过程。

![FluidCursor Multi-Shape & Custom Style Showcase](shapes_preview.png)

> 11 种系统指针与两种抓手的 GPU 实渲预览：第 3 行展示输入法/文字竖线（I-Beam）快速移动时平滑收拢融入拖尾，第 4 行展示浏览器/应用抓手从张手到握拳的连续形变。

---

## 核心特性 / Highlights

- **统一 SDF 液态变形融合**
  - **跨应用抓手**按图案识别浏览器和桌面软件中的张手、握拳指针，支持 Chromium、Qt 等常见手形。按下主键时仅收拢手指，掌心位置和尺寸保持不变，松开后跟随应用指定的指针恢复。图案不匹配、应用自行绘制鼠标或系统拒绝隐藏时，保留原图标。关闭「移动时隐藏原生指针（融合）」后仅显示拖尾。
  - 完整适配 **标准箭头、小手、文字输入竖线（I-Beam）、四向窗口拉伸箭头（`↔` / `↕` / `↖↘` / `↗↙`）、精密十字准星、四向移动箭头、后台加载旋转环（`AppStarting`）与忙碌加载旋转环（`Wait`）**，打开软件或后台加载转圈时不再突兀切回原生光标；非标准应用自定义光标（如画笔、特殊游戏准星）自动保留原生显示。
  - **跨形态丝滑过渡**：不同形态切换时在 2D 距离场中连续液态形变（带 145ms 三次缓动与中途折返无跳变倒带）；窗口边缘滑向四角时，双向拉伸箭头直接沿最短角顺滑旋转对准。
  - **斜边质心液态变形 & 零微移晃动**：低速或轻微左右瞄准时箭头绝对锁定默认倾角、零尾迹不晃眼；高速甩动时箭头前端与底座同步向**斜边视觉质心**收拢融进拖尾，停下按顺/逆时针弧线自然旋正。
  - **两种拖尾物理引擎 + 最高 128 节点向心样条**：默认采用速度驱动平滑拖尾，也可在设置中一键切换 **物理运动模糊拖尾**（按帧间位移与帧间隔物理映射拖尾长度）；轨迹升级为 **向心 Catmull-Rom 样条（最高 128 节点）**，彻底消除大幅快甩时的段落感。
- **原生图形设置面板、深度自定义、隐藏托盘与静止自动隐藏**：
  - **纯图形预览按钮设置面板**：双击托盘或按 `Ctrl + Alt + S` 打开设置面板，**颜色主题（6 种）、指针样式（4 种）、拖尾风格（5 种）全部改为纯矢量可视化预览按钮**，所见即所得点击即切，告别繁琐下拉菜单；内置实时滑块、自定义 HEX 调色盘、版本号显示与一键检查更新。
  - **6 种颜色主题**：`mist`（极简雾白）、`skydive`（冰蓝清透）、`obsidian`（墨曜暗灰，高对比描边强化）、`pure`（极轻幽影）、`invert`（黑白双极高反差自适应，黑底白底均清晰可见）与 `custom`（自定义 HEX 配色）。
  - **4 种指针样式**：`skydive`（圆角无柄箭头）、`classic`（经典带柄锐角箭头）、`osu`（osu! 风格圆环准星）、`dot`（极简悬浮光点）。
  - **5 种拖尾风格 + 3 项高速特效**：`comet`（液态彗星流光）、`neon`（霓虹辉光丝带）、`beads`（osu! 光点尾迹）、`minimal`（极细轻盈丝线）、`fluid`（流体虹彩涡流），支持独立开关 **速度分级配色 / 空间斩击 / 火花粒子**。
  - **晃动鼠标放大定位 + 截图自动隐藏 + 快捷键可开关自定义**：支持 macOS 风格的快速晃动放大定位、一键在截屏/录屏中隐藏指针叠层（`WDA_EXCLUDEFROMCAPTURE`）、关闭或自定义全局快捷键、以及按前景进程名自动暂停的 `disabledProcesses` 黑名单。
  - **隐藏系统托盘图标 & 平滑静止自动隐藏**：支持一键隐藏托盘图标与 1 ~ 30 秒无操作渐隐恢复，隐藏期间 0% CPU / 0% GPU。
- **原生极致性能与高稳定性渲染管线**：
  - 纯 **C++20 静态编译单文件（~504 KB）**，无 Electron、无 .NET GC 停顿、零第三方运行库依赖。
  - **零黑屏防污染渲染管线**：`FLIP_DISCARD` + 全屏硬件快速清屏（Fast Clear）+ 紧贴轨迹的**方向包围盒（OBB，斜向滑动减少 60%+ 无效像素着色）** + `SetMaximumFrameLatency(1)` 1 帧背压，彻底避免部分显卡驱动下的局部脏矩形黑屏/橡皮擦残留，同时保持低配核显高刷不卡顿。
  - **窗口线程与 GPU 渲染线程彻底解耦** + **多显示器原生刷新率高精度定时同步** + `Per-Monitor DPI V2` 自动适配 + **静止 0% CPU 自动休眠**。
  - **原生兼容 Win11 自动隐藏任务栏**：为叠层窗口设置 `NonRudeHWND` 属性并在自动隐藏任务栏边缘自动留出 1px 触发间隙，在最大化/全屏软件下依然可顺畅呼出任务栏。
- **全面系统界面覆盖与防丢光标守卫**：
  - **免提权直通任务栏与系统设置**：通过实机 `GW_HWNDPREV` 实时 Z-Order 与 `GetWindowBand` 精准判断，不再对 Win11 任务栏、系统托盘弹窗、Windows 设置、微软商店、计算器、终端等普通同级系统界面误退让。
  - **内置一键系统界面覆盖（UIAccess，无需安装 Windows SDK）**：在设置面板点击按钮即可自动将 `uiAccess="true"` 清单嵌入并本机自签名安装到 `C:\Program Files\FluidCursor`，合法进入 `ZBID_UIACCESS` 层级直接覆盖开始菜单、Win11 控制栏、系统输入法选字框与打开方式窗口，并支持随时一键彻底卸载与清理证书。
  - **内核阻塞守卫进程（`--cursor-guardian`）**：平时 0% CPU 休眠等待，即便被任务管理器强杀也会在 1ms 内自动调用 `SPI_SETCURSORS` 还原全部系统鼠标图标；另附 `restore_cursor.ps1` 一键恢复脚本。

---

## 快速上手 / Quick Start

1. 前往 [Releases](https://github.com/lyfiiu/FluidCursor/releases/latest) 下载 `FluidCursor-win64-portable.zip` 并解压到任意文件夹。
2. 双击运行 `FluidCursor.exe`（启动后出现在右下角系统托盘；若程序已在运行，再次双击可直接唤出设置面板）。
3. 全局快捷键：
   - **`Ctrl + Alt + M`**：一键暂停 / 恢复动态变形特效
   - **`Ctrl + Alt + S`**：随时打开设置面板（隐藏托盘图标后也能快速唤出）
4. **双击右下角托盘图标**打开原生图形设置面板，拖动滑块与调色盘实时生效；**右键托盘图标**可快速切换主题、指针/拖尾样式、自动隐藏与开机自启。

### 系统要求

- Windows 10 (1803+) / Windows 11 64-bit
- 支持 Direct3D 11 的显卡（支持多显示器与高刷新率）

---

## 配置参数 (`config.json`)

| 参数 | 默认值 | 说明 |
| --- | --- | --- |
| `preset` | `"mist"` | 预设主题：`mist` / `skydive` / `obsidian` / `pure` / `invert`（黑白高反差）/ `custom`（启用下方自定义 HEX 配色） |
| `cursorStyle` | `"skydive"` | 指针样式：`skydive`（圆角无柄）/ `classic`（经典带柄）/ `osu`（圆环准星）/ `dot`（悬浮光点） |
| `trailStyle` | `"comet"` | 拖尾风格：`comet`（彗星流光）/ `neon`（霓虹丝带）/ `beads`（osu! 光点）/ `minimal`（极细丝线）/ `fluid`（流体虹彩涡流） |
| `arrowSize` | `22.0` | 静止指针逻辑尺寸（DIP，自动按各屏幕 DPI 缩放） |
| `trailWidth` | `10.5` | 拖尾头部直径（DIP） |
| `trailDurationMs` | `175.0` | 拖尾存留时长（毫秒；在物理运动模糊模式下作为快门曝光倍率基准） |
| `trailOpacity` | `0.42` | 拖尾基础不透明度（`0.05` ~ `1.0`） |
| `speedColors` | `true` | 速度分级配色。拖尾从两侧的主题色渐变到白色中心，速度越快，白色区域越宽、拖尾越实。按 `Ctrl + Alt + S` 在「外观与高速特效」中单独开关。 |
| `arrowOpacity` | `0.94` | 静止指针不透明度（`0.20` ~ `1.0`） |
| `morphStartSpeed` | `240.0` | 开始变形融入拖尾的速度阈值（逻辑 px/s，低于此值零尾迹） |
| `morphFullSpeed` | `1050.0` | 完全融进拖尾的速度阈值（逻辑 px/s） |
| `slashEffect` | `true` | 空间斩击。高速时高光沿轨迹向后延伸，随速度加宽，两侧柔和淡出。可在设置的「外观与高速特效」中单独开关。 |
| `morphInMs` | `60.0` | 加速融入拖尾的过渡时间（毫秒） |
| `morphOutMs` | `120.0` | 停下恢复指针的过渡时间（毫秒） |
| `pauseInFullscreen` | `true` | 全屏游戏和独立播放器自动暂停。Chrome、Edge、Firefox 等常见浏览器的网页全屏继续显示流动指针，播放器主动隐藏指针时仍跟随隐藏。未识别的浏览器可关闭此项。 |
| `clickPulse` | `true` | 点击时微缩按压与柔和光环反馈 |
| `physicsMotionBlur` | `false` | 启用物理运动模糊模式（按真实快门曝光窗口与瞬时速度生成不拖沓的物理运动模糊拖尾） |
| `shakeToLocate` | `false` | 快速晃动鼠标时平滑放大指针便于在大屏/多屏下快速定位 |
| `excludeFromCapture` | `false` | 开启后通过 `WDA_EXCLUDEFROMCAPTURE` 在截图与录屏软件中自动隐藏自定义指针图层 |
| `enableHotkeys` | `true` | 是否注册全局快捷键（关闭可彻底避免与其他软件快捷键冲突） |
| `toggleHotkey` | `"Ctrl+Alt+M"` | 暂停 / 恢复特效的全局快捷键（支持 `Ctrl`/`Alt`/`Shift`/`Win` + 字母/数字/`F1`~`F24`） |
| `settingsHotkey` | `"Ctrl+Alt+S"` | 打开设置面板的全局快捷键 |
| `hideTrayIcon` | `false` | 隐藏系统托盘图标（可按快捷键或再次运行 `FluidCursor.exe` 唤出设置） |
| `glowStrength` | `0.18` | 柔光外晕强度（`0.0` ~ `1.0`） |
| `sparkParticles` | `true` | 火花粒子。高速移动时，柔和的短光痕沿拖尾两侧散开，随拖尾时长衰减，最多同时显示 32 颗。可在设置的「外观与高速特效」中单独开关。 |
| `autoHideDelaySec` | `0.0` | 静止自动隐藏延迟（秒，`0` 为关闭，如 `3.0` 表示无操作 3 秒平滑渐隐） |
| `maxTrailNodes` | `48` | 轨迹样条节点上限（`12` ~ `128`，调高可消除快甩弧线段落感，低配核显可调低降负载） |
| `disabledProcesses` | `[]` | 进程黑名单数组（如 `["League of Legends.exe"]`），前台为指定窗口（含无边框全屏游戏）时自动暂停 |
| `customColor` | `"#DCE4F0"` | 自定义模式（`preset: "custom"`）指针主体 HEX 颜色 |
| `customAccent` | `"#7EC8FF"` | 自定义模式描边与拖尾光晕 HEX 强调色 |
| `customTrailColor` | `""` | 自定义模式拖尾核心 HEX 颜色（留空自动由主体色与强调色混合） |

---

## 一键覆盖开始菜单 / 控制栏 / 系统输入法（UIAccess 模式）

默认绿色便携版免安装即可覆盖任务栏、托盘弹窗、Windows 设置与日常应用；如果你还希望指针**直接渲染在开始菜单、Win11 控制栏与系统自带输入法选字框之上**，直接打开设置面板点击 **「一键启用系统界面覆盖」** 即可（内置原生 Win32 资源写入，**无需安装 Windows SDK 或任何外部工具**，仅在本地生成自签名证书并安装至 `C:\Program Files\FluidCursor`，随时可在设置中一键彻底卸载）。

设置面板和安装脚本都会保留安装目录中已有的 `config.json`。只有目标配置不存在时，才从便携版导入设置。更新时请直接运行新版安装脚本，先卸载会删除安装目录及其中的设置。

也支持通过脚本安装或卸载：

```powershell
powershell -ExecutionPolicy Bypass -File .\install_uiaccess.ps1
# 卸载与移除本地自签名证书：
powershell -ExecutionPolicy Bypass -File .\uninstall_uiaccess.ps1
```

---

## 从源码编译 / Build from Source

需要 Visual Studio 2022（含「使用 C++ 的桌面开发」工作负载）与 Windows 10/11 SDK：

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1
```

编译产物输出到 `build\FluidCursor.exe`。可使用内置离线渲染模式生成 GPU 视觉校验图：

```powershell
.\build\FluidCursor.exe --render-preview preview.png --render-shapes shapes_preview.png
```

## License

[MIT](LICENSE)
