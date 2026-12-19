# FluidCursor

[![Build Windows x64](https://github.com/lyfiiu/FluidCursor/actions/workflows/build.yml/badge.svg)](https://github.com/lyfiiu/FluidCursor/actions/workflows/build.yml)
[![Release](https://img.shields.io/github/v/release/lyfiiu/FluidCursor)](https://github.com/lyfiiu/FluidCursor/releases/latest)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

轻量、极致丝滑的 Windows 动态变形指针与流光拖尾桌面工具 — **快速移动时箭头顺滑融进流线拖尾，停下来再自然舒展恢复为箭头**。

A lightweight, GPU-accelerated Windows desktop cursor overlay built with native **C++20 + Direct3D 11 + DirectComposition + HLSL 2D SDF**. Your rounded dart pointer seamlessly melts into a sleek tapered comet trail during fast motion and smoothly blooms back into a crisp arrow when you stop.

![FluidCursor Morph & Theme Preview](preview.png)

> 预览图由内置 GPU 着色器在 4K 150% DPI 下直接渲染生成：从左到右为静止（`morph = 0`）→ 起步流线融化 → 高速过渡 → 极速全融合拖尾（`morph = 1`），依次展示深/浅背景下的 **极简雾白**、**Skydive 冰蓝清透**、**墨曜暗灰** 主题效果。

---

## 核心特性 / Highlights

- **统一 SDF 液态变形融合**：
  - 静止与微移精准点选时呈现 4K 亚像素矢量锐利的 **Skydive 风格圆角无柄箭头**（热区 1:1 锁定最尖端）。
  - 加速滑动时，箭头顺着运动切线自然偏转、双翼收拢，并通过 `smin` 距离场与 Catmull-Rom 平滑样条拖尾无缝液态融合，彻底杜绝自交亮斑与头部接缝。
  - 停下时拖尾干脆收尾，头部平滑舒展回正。
- **原生极致性能（零卡顿）**：
  - 纯 **C++20 静态编译单文件（~390 KB）**，无 Electron、无 .NET GC 停顿、零第三方运行库依赖。
  - **Direct3D 11 + DirectComposition** 硬件预乘 Alpha 合成（`WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED | WS_EX_TRANSPARENT`），点击、拖拽、滚轮 100% 跨进程穿透。
  - **多显示器独立 VBlank 同步**（如 4K 160Hz 主屏不被 60Hz 副屏拖慢）+ `Per-Monitor DPI V2` 自动适配。
  - **Raw Input 独立线程采集** + **静止 0% CPU / 0% GPU 自动休眠**，一动鼠标微秒级唤醒。
- **日常安全与防丢光标机制**：
  - 仅接管常规标准箭头，悬停文字输入框（I-beam）、窗口边缘缩放光标等保留原生清晰形态。
  - 自动识别全屏游戏/视频并暂停恢复原生指针；鼠标进入任务栏、开始菜单、提权窗口等更高 Z-Order 区域时自动退让显露原生光标。
  - **内核阻塞守卫进程（`--cursor-guardian`）**：平时 0% CPU 休眠等待，即便被任务管理器强杀也会在 1ms 内自动调用 `SPI_SETCURSORS` 还原 Windows 原生鼠标图标；另附 `restore_cursor.ps1` 一键恢复脚本。

---

## 快速上手 / Quick Start

1. 前往 [Releases](https://github.com/lyfiiu/FluidCursor/releases/latest) 下载 `FluidCursor-win64-portable.zip` 并解压到任意文件夹。
2. 双击运行 `FluidCursor.exe`（无主窗口，启动后出现在右下角系统托盘）。
3. 全局快捷键：**`Ctrl + Alt + M`** 一键暂停 / 恢复效果。
4. 右键托盘图标可一键切换 4 套预设风格、开关点击波纹、开机自启，或点击 **「编辑参数配置 (config.json)」** 修改参数——保存后**自动热加载即时生效**。

### 系统要求

- Windows 10 (1803+) / Windows 11 64-bit
- 支持 Direct3D 11 的显卡（支持多显示器与高刷新率）

---

## 配置参数 (`config.json`)

| 参数 | 默认值 | 说明 |
| --- | --- | --- |
| `preset` | `"mist"` | 预设主题：`mist`（极简雾白）/ `skydive`（冰蓝清透）/ `obsidian`（墨曜暗灰）/ `pure`（极轻幽影） |
| `arrowSize` | `22.0` | 静止箭头逻辑尺寸（DIP，自动按各屏幕 DPI 缩放） |
| `trailWidth` | `10.5` | 拖尾头部直径（DIP） |
| `trailDurationMs` | `175.0` | 拖尾存留时长（毫秒，越小越干脆） |
| `trailOpacity` | `0.42` | 拖尾峰值不透明度（`0.05` ~ `1.0`） |
| `arrowOpacity` | `0.94` | 静止箭头不透明度（`0.20` ~ `1.0`） |
| `morphStartSpeed` | `240.0` | 开始变形融入拖尾的速度阈值（逻辑 px/s，低于此值保持稳健箭头） |
| `morphFullSpeed` | `1050.0` | 完全融进拖尾的速度阈值（逻辑 px/s） |
| `morphInMs` | `42.0` | 加速融入拖尾的过渡时间（毫秒） |
| `morphOutMs` | `105.0` | 停下恢复箭头的过渡时间（毫秒） |
| `hideSystemArrow` | `true` | 是否接管并隐藏系统原生箭头实现融合变形 |
| `pauseInFullscreen` | `true` | 全屏游戏/视频自动暂停 |
| `clickPulse` | `true` | 点击时微缩按压与柔和光环反馈 |
| `glowStrength` | `0.18` | 柔光外晕强度（`0.0` ~ `1.0`） |

---

## 从源码编译 / Build from Source

需要 Visual Studio 2022（含「使用 C++ 的桌面开发」工作负载）与 Windows 10/11 SDK：

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1
```

编译产物输出到 `build\FluidCursor.exe`。可使用内置离线渲染模式生成 GPU 视觉校验图：

```powershell
.\build\FluidCursor.exe --render-preview preview.png
```

## License

[MIT](LICENSE)
