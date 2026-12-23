# FluidCursor for macOS

<img src="docs/icon-1024.png" width="180" alt="FluidCursor 图标">

> 轻量、丝滑的 macOS 动态变形指针与流光拖尾。快速移动时圆角箭头顺滑融进流线彗星拖尾，停下来再自然舒展恢复为箭头。
>
> 这是 [lyfiiu/FluidCursor](https://github.com/lyfiiu/FluidCursor)（Windows / C++20 + D3D11 + DirectComposition）核心体验的 **macOS 原生移植版**：Swift + Metal 重写，运行时编译着色器，无 Electron、无 .NET。
>
> 上游合并讨论：<https://github.com/lyfiiu/FluidCursor/issues/10>（源码分支：<https://github.com/Azhu9701/FluidCursor/tree/macos-port/macos>）

![preview](preview.png)

> 10 套主题对照（`--render-themes` 生成，同一份 GPU 着色器离屏渲染）：
>
> ![themes](docs/themes.png)
>
> 每套主题的拖尾沿长度做双色渐变（头部亮、尾端换色），发光主题额外加宽外晕。
>
> 速度分级配色 + 空间斩击（`--render-heat` 生成）：同一套主题下，速度越高越向「白热色」靠拢；
> 速度再往上会浮出一道细锐刀光核心与沿运动方向拉长的火花头，低速完全没有。
> 每套主题还有独立的拖尾粗细系数（`trailWidthScale`），新主题整体更细。
>
> ![heat](docs/heat.png)
>
> 下面这张是多段变形过程，由 `--render-preview` 生成：从左到右为静止（`morph = 0`）→ 起步融化 → 高速过渡 → 全速融合拖尾（`morph = 1`），上排「极简雾白」在深色背景，下排「墨曜暗灰」在浅色背景。

## 特性

- **速度驱动的液态变形**：低速精确定位时零尾迹零晃动；超过阈值后箭头在 2D SDF 中连续融进 Catmull-Rom 圆头尖尾拖尾，停下直接舒展回箭头（融入 42ms / 舒展 105ms 可调）。
- **可选的自绘 SDF 箭头**：`hideSystemArrow: true` 时用 Metal 逐像素计算圆角箭头（带外晕、投影、描边），与拖尾在同一距离场里融合。默认 `false` 为 overlay 模式——只叠加拖尾、保留原生箭头（原因见「已知限制」，macOS 后台进程无法隐藏系统光标）。
- **原生性能**：Metal 硬件合成，`CAMetalLayer` + 顶层层级无边框窗口；移动时 60Hz 轮询光标 + 逐帧渲染，静止后自动降频到 ~5Hz keep-alive 重绘（WindowServer 会回收长期不更新的图层内容），CPU/GPU 占用极低；鼠标一动立刻回到 60Hz。
- **多显示器 / Retina**：每块屏幕一个 overlay 窗口，各自按 `backingScaleFactor` 渲染，点/拖/滚轮全部穿透（`ignoresMouseEvents`）。注意 `NSWindow(contentRect:screen:)` 的 rect 按该屏坐标系解释，多屏必须传屏内坐标。
- **配置热加载**：改 `config.json` 保存即生效，不用重启。

## 快速上手

1. 打开 `FluidCursor.app` —— **不需要任何辅助功能 / 输入监控权限**。
   macOS 上通过 60Hz 轮询系统光标位置驱动（`CGEvent(source:)` 免权限），而不是事件 tap；
   实测事件 tap 在 mac 上会批量投递陈旧坐标，算不出真实速度。
2. 菜单栏出现光标图标即启动成功，移动鼠标即可看到流光拖尾。
3. 全局快捷键 **⌃⌥M** 暂停 / 恢复效果。
4. 右键菜单栏图标：切换 10 套主题、调参面板、开关「隐藏系统箭头（自绘光标）」、打开配置文件、应急「恢复系统光标」、退出。

## 调参面板

菜单栏图标 → **调参面板…**（也可用 `open -a FluidCursor --args --show-tuner` 直接打开）：

![tuner](docs/tuner.png)

- 主题下拉 + 12 个滑块：箭头大小 / 拖尾粗细 / 拖尾时长 / 拖尾浓度 / 变形阈值 / 全速阈值 / 柔光 / 边缘锐度 / 箭头不透明度 / 越快越亮 / 空间斩击 / 火花粒子
- **拖动即时生效**（只改内存，不写盘），点「保存到 config.json」才落盘
- 「恢复默认」一键回到出厂参数；关掉面板不影响后台运行

## 急停闪光

速度相对「近期峰值」掉到 45% 以下（甩到一半突然停住）时，以光标为中心炸开一次扩散环 + 爆闪，0.26 秒淡出。
强度随 `slashAmount` 联动（设为 0 则不闪），引擎自检里有一条 `急停闪光触发` 断言覆盖。

![flash](docs/flash.png)

## 配置参数

运行时读取 `~/Library/Application Support/FluidCursor/config.json`（首次启动时按下列出厂默认值自动生成）；仓库里的 [`config.json`](config.json) 是同一份默认配置的示例。改完保存即热加载。

| 参数 | 默认值 | 说明 |
| --- | --- | --- |
| `preset` | `"mist"` | 主题（10 套）：`mist` 极简雾白 / `skydive` 冰蓝清透 / `obsidian` 墨曜暗灰 / `pure` 极轻幽影 / `neon` 霓虹品红 / `aurora` 极光青蓝 / `ember` 熔金余烬 / `cyber` 赛博青洋红 / `prism` 棱镜彩虹 / `nebula` 星云紫粉 |
| `arrowSize` | `22.0` | 静止箭头逻辑尺寸（pt，自动按屏幕 DPI 缩放） |
| `trailWidth` | `10.5` | 拖尾头部直径（pt） |
| `trailDurationMs` | `175.0` | 拖尾存留时长（毫秒，越小越干脆） |
| `trailOpacity` | `0.42` | 拖尾峰值不透明度（0.05 ~ 1.0） |
| `arrowOpacity` | `0.94` | 静止箭头不透明度（0.20 ~ 1.0） |
| `morphStartSpeed` | `240.0` | 开始变形融入拖尾的速度阈值（pt/s） |
| `morphFullSpeed` | `1050.0` | 完全融进拖尾的速度阈值（pt/s） |
| `morphInMs` | `42.0` | 加速融入拖尾的过渡时间（毫秒） |
| `morphOutMs` | `105.0` | 停下恢复箭头的过渡时间（毫秒） |
| `hideSystemArrow` | `false` | 是否隐藏系统箭头改用自绘光标。macOS 26/27 后台进程隐藏无效，默认 overlay 模式（只叠加拖尾） |
| `edgeSharpness` | `0.5` | 边缘锐度：0.35 极锐 ~ 1.2 最柔，控制自绘元素 AA / 投影 / 描边宽度 |
| `speedTint` | `0.8` | 速度分级配色强度：0 = 关闭（与旧版完全一致），1.5 最快变白亮，越大「越快越亮」越明显 |
| `slashAmount` | `1.0` | 空间斩击刀光强度：0 = 关闭（纯拖尾 + 关闭急停闪光），1.5 更夸张；只在高速出现 |
| `particleAmount` | `0.7` | 火花粒子强度：0 = 关闭，1 = 默认，2 = 更密；高速甩动时从光标向后抛出 |
| `clickPulse` | `true` | 按下时轻微收缩反馈 |
| `glowStrength` | `0.18` | 柔光外晕强度（0.0 ~ 1.0） |

## 从源码构建

需要 macOS 14+ 与 Xcode CommandLineTools（`xcode-select --install`）：

```bash
cd macos
./build.sh                    # 产物 build/FluidCursor.app（ad-hoc 签名）
```

`./build.sh` 会把 `Resources/FluidCursor.icns` 打进 `.app` 的 `Resources/` 并写入 `Info.plist` 的 `CFBundleIconFile`；图标母版是 `docs/icon-1024.png`，可用 `swift tools/make_icon.swift <out.png>` 重新生成。

自检与离屏预览（不需要真机交互）：

```bash
./build/FluidCursor.app/Contents/MacOS/FluidCursor --selftest
./build/FluidCursor.app/Contents/MacOS/FluidCursor --render-preview preview.png
```

## 与 Windows 版的差异

这是**核心版**移植，保留：速度驱动 morph、Claude/D3D 同源的拖尾采样与 SDF 造型（默认 overlay 模式只叠加拖尾，可开启自绘箭头）、4 套原始主题 + 6 套新增主题、拖尾参数、调参面板、菜单栏与快捷键、配置热加载。

暂未包含：9 种指针形态（小手 / I-Beam / 拉伸 / 十字 / 移动）与跨形态过渡、点击波纹、全屏应用自动暂停、内核级光标守卫进程（Mac 上进程退出时系统会自动恢复光标，菜单里另有「恢复系统光标」应急项）。

## 已知限制与 macOS 系统限制

- **系统光标隐藏在 macOS 26/27 上对后台进程不可用**：`CGDisplayHideCursor` 与私有 `CGSHideCursor` 都返回成功（错误码 0）但光标仍可见，
  已用 `screencapture -C` 抓图 + 连续调用 10 次等方式三重验证。因此本移植版默认 **overlay 模式**：不隐藏原生箭头，只在它身后叠加流光拖尾。
  想尝试自绘光标可把 `hideSystemArrow` 改回 `true`（在有权限/系统允许的环境里有效）。
- `edgeSharpness`（默认 0.5）控制自绘元素边缘锐度：越小越锐；拖尾与自绘箭头的 AA、投影、描边宽度都随它缩放。
- 菜单栏图标很拥挤时，系统可能把新图标排到靠外或进入隐藏区。
- 菜单栏「恢复系统光标（应急）」可在任何异常时一键还原原生光标。
- 未经公证，首次打开若被 Gatekeeper 拦住，右键 → 打开，或 `xattr -dr com.apple.quarantine FluidCursor.app`。

## License

MIT。上游项目：<https://github.com/lyfiiu/FluidCursor>（MIT）。
