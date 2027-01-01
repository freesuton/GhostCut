# GhostCut Windows 与 Mac 对齐清单

## 每个阶段的交付标准

以同一工作区的 Mac 版 GhostCut 为产品基准。每个 Windows 阶段只开放已有 Mac 功能的子集，沿用功能名称、层级、位置、默认值、启用条件、操作过程和编辑结果。未移植的功能在开发版中暂不展示，不用无效按钮占位。安装、系统文件选择器和窗口外框按平台处理，快捷键中 Command 对应 Ctrl。

每次提交前记录对应的 Swift 文件、测试场景、两端结果和未解决差异。对照范围包含以前的阶段。发现差异先修复或标为未通过。最终验收必须覆盖 Mac 全部功能和编辑界面，不能只核对已移植的部分。

本次 Dev 0.7.5 参考本地 Mac 工作区（基于 af4368f，含未提交的 Swift 修改，特别是插入预览）。复现对照测试时需要这份对应的 Swift 源码。后续每次验收记录所用的 Mac 版本和 Windows 构建号。

## 阶段与对照范围

| 阶段 | Mac 源码，均相对于 GhostCut/ | 验收重点 | 当前状态 |
| --- | --- | --- | --- |
| 1 工作区与素材 | UI/Theme、ContentView、LibraryView、PreviewView、InspectorView，Model/Workspace、SourcePreview | 空状态、面板比例、搜索、悬停、选中、源视频定位、预览缩放与播放 | 已实现部分，待 Windows 实机对照 |
| 2 时间轴与基础输出 | UI/TimelinePanel、TimelineLayout、TimelineCanvas，Model/EditorModel、Project，App/Shortcuts，Engine/Exporter | 轨道、插入、修剪、联动、分割、标记、快捷键、淡入淡出、导出 | 已实现部分，待 Windows 实机对照 |
| 3 工程与工作区 | Model/Project、Workspace、MediaFolders，UI/TabStrip、SettingsView | 双向打开和保存、旧工程、缺失媒体重连、文件夹、多个标签页、恢复和首选项 | 0.7.8 已完成双向 Codable 往返、跨平台路径/隐藏媒体/LUT 迁移自动化验证，待真实 Mac App 与 Windows 实机对照 |
| 3.1 时间轴与序列 | UI/TimelinePanel、TimelineCanvas、InspectorView、ExportSheet，Model/EditorModel、Project，App/Shortcuts | 缩放滚动、轨道名、剪贴板、波纹裁剪、入出点、范围导出、帧率 | 已接入基础剪辑子集，待 Windows 实机对照 |
| 4 画布与完整剪辑 | UI/PreviewView、InspectorView、ExportSheet，Engine/TimelineCompositor、ClipEffects、CaptionRenderer，Model/ZoomMove、ColorGrade、SpeedRamp | 画布选择框与变换、文字输入、字幕、变速、关键帧、转场、调色、音频处理、多帧率、HDR、输出设置 | 0.7.7 已对齐 10 位 HLG 预览、Mac 调色与色调映射数学、Rec.709/HLG 色彩标记与 FCPXML 1.10 结构，物理 HDR 屏幕与显卡实机仍待对照 |
| 5 防抖和音频分离 | Engine/Stabilization、AudioSeparation，UI/InspectorView、TimelineCanvas | 三种模式、分析与取消、剪裁重分析、缓存、仅人声或背景、还原、右键菜单 | 0.5.0 开发版已接入，待 Windows 实机验证 |
| 6 AI 与自动化 | MCP/、Magic/、UI/MagicPopover | 连接流程、工具参数和返回值、多个客户端、光标、错误处理与撤销 | 0.7.9 完成 5 端配置备份/BOM/CRLF/路径迁移/冲突防护与 5 路真实 stdio 并发联调，物理客户端真机联调待 Phase 8 实机比对 |
| 7 发布验收 | App/、Model/、UI/、Engine/、MCP/、Magic/ 全量复查 | 逐项核对菜单、快捷键、所有检查器、设置、弹窗、项目互通、输出与性能；验证安装升级和卸载 | 0.8.0 已完成 Phase 7 全量与 Phase 8 非实机发布工程项（20/20 CTest + x64 交叉编译 + 更新源/发布/CI 签名流水线），物理 Windows 11 实机验收已按要求暂缓（见 PHASE8_QA.md） |

## 自动检查

在 Windows 构建中执行 CTest。Mac 的 UI、模型和快捷键变更也触发 Windows 工作流。

- `mac_reference` 从 Swift 读取四套配色、标签页和面板尺寸、画幅预设、工具栏顺序、插入阈值和全部 51 项 Mac 快捷键默认值，并检查 25 项动作映射。Mac 更新时先审查变化，再执行 `python Windows/Tests/mac_reference.py --write`，核对差异后重跑测试。
- `timeline` 验证初始轨道、占用时的放置、插入阈值、组合与联动、锁定、修剪、分割、波纹删除与裁剪、关闭间隙、删除轨道、帧率换算和撤销重做。
- `window` 和 `gestures` 加载 Qt 编辑器，检查布局尺寸、素材预览、播放、拖放、修剪、标记区与时间尺分离、剪刀、缩放手柄、入出点、快捷键、检查器效果菜单和主预览与导出预览的帧时间戳。给 test_ui 传入 PNG 输出路径可记录测试画面。
- `media` 用合成素材检查预览和导出的帧数、叠层区间、音频时序，选区导出的首尾帧和音频长度，以及竖屏序列中的视频淡入、隐藏和静音。
- `effects` 用合成素材验证变速切点、倒放顺序、定格时长、转场混色、遮罩像素、调色与 LUT、属性撤销、WAV 编码、HLG 标记和 FCPXML 的语法及变速采样。
- `projects` 检查跨工程复制、轨道名称、范围和帧率保存、分组和标记数据、标签独立性、保存与恢复、自动保存关闭时的崩溃恢复、移动目录和重连、素材移除与撤销、文件冲突、旧扩展名、变换数据保留和 25 fps 导出帧数。
- macOS 环境的 `swift_roundtrip` 使用 Swift 源文件中的 Codable 声明生成一个 25 fps 关联音视频工程。Qt 版分割并另存，再由 Swift 解码检查片段、时间点、关联、标记、入出点、轨道名、素材、HDR、变速曲线、字幕修正、调色、遮罩和均衡器。另测 Windows 新建的空序列和中文标题。同时验证防抖轨迹、透视四角、强度关键帧及音频分离模式，测试用不到的可选特效类型以空类型替代，本测试不覆盖完整 Mac App 和特效渲染。
- Windows 环境另跑 `Tests/installer.ps1`，验证自选路径、升级与卸载。

## 每个阶段都要做的实机复核

1. 两端使用相同素材、相同逻辑窗口尺寸、时间轴缩放和播放头位置。保存空工程、悬停、选中、拖动中、右键菜单、播放、导出等状态的成对截图。检查 Windows 100%、125%、150% 和 200% 显示缩放下的文字、图标、对齐、裁切和点击范围。
2. 用同一组输入逐步比较选区、播放头、轨道、片段入出点、预览与提交位置、撤销后的状态。覆盖鼠标、键盘和触控板。尤其检查素材预览和标记区点击不移动播放头、未达到插入阈值时不推移后方片段。
3. 对同一序列导出，按时间戳抽帧比对画幅、叠层、画面和声音。检查首尾帧、剪切点、音画同步、丢失素材、取消和失败后的恢复。保留测试工程及差异记录。
4. 逐项标注通过、待复测或缺失。自动检查不能证明跨平台截图一致，也不能代替真实 Windows 环境的性能和交互测试。

## Dev 0.4.5 实机复核与已知差异

- 先复制一份正常的 25 fps 工程和相邻素材目录。在 Windows 打开、分割、另存后回 Mac 打开。对照音视频链接、组、轨道状态、标记时间和相对路径。备份用于避免默认自动保存写回原件。
- 用 Ctrl+N 同时打开两个工程，在不同播放头位置切换、撤销、关闭和重新启动。分别验证开启、关闭自动保存时的行为。测试取消关闭多个标签页、修改磁盘上的原工程、未命名工程恢复。
- 在资源管理器的“打开方式”中选择 GhostCut Dev，核对已运行时是否转到现有窗口。移动或重命名素材目录后用 Locate 重连。Windows 不能使用 Mac 的文件书签自动查找重命名的文件。
- 含未知变换或转场、无法读取的防抖数据、旧版 Mac 语音隔离、Mac 倒放来源记录的工程进入受保护模式。可查看时间轴、重连素材、另存副本。预览不渲染未移植的图层与效果，时间轴编辑和导出停用。同轨重叠、无法安全表达的时间或未知文件版本会拒绝打开。
- 新工程默认 30 fps SDR。打开已有工程时按工程帧率处理。已提供 MP4、WAV、可选 FCPXML、General 和已移植操作的 Shortcuts。更新设置仍待移植。预览采用 FFmpeg 重新生成，复杂长片的响应时间和命令长度仍有限制。
- Windows 使用 File 和 Edit 菜单按钮和应用内设置窗口。字体、菜单、触控板、不同 DPI 的外观及安装升级流程仍需 Windows 真机对照。


### 3.1 新增复核场景

1. 新建工程并导入 25 fps 视频，分别测试 Match 与 Keep Current。手动改为 48 fps 并撤销。核对片段边界、标记和播放头对应的时间。
2. 跨工程复制多个关联片段，检查同路径素材复用、链接独立和撤销后的素材库。右键复制属性，核对增益、淡入淡出、变换和效果。
3. 比较 Q/W 在选中与未选中状态下的轨道范围。给轨道起中文名，删除另一条轨道后保存、重开，再检查名称和素材关联。
4. 用 I/O 设置范围、拖动两端、循环播放，分别导出选区和完整时间轴。检查导出面板中选区和完整时间轴的时长。
5. 检查缩放手柄、Ctrl 加滚轮及触控板捏合时的锚点。Qt 离屏手势测试只覆盖模拟鼠标和快捷键，不能验证真实 Windows 触控板驱动和显示效果。

### 4.0 首批复核场景

1. 使用含音频的视频、图片叠层和竖屏手机视频。暂停播放，选择一个可见片段。在 50% 预览倍率下将片段放大到 150%，核对画布外的选框、片段实际尺寸与画布裁切范围。拖动时检查播放头不变，撤销一次应恢复拖动前的位置。
2. 分别给 Scale、X 和 Y 打开菱形动画。核对 In、In/Out、Out、From、线性和缓动。横拖节点改时间，竖拖改数值。分割、修剪、波纹裁剪并撤销。复制属性到不等长片段，核对时间点按比例变化。
3. 用 Swift 的 ClipTransform、ZoomMove 和 AxisMove 声明生成带动画的工程，由 Qt 分割并保存，再由 Swift 验证两段的时间点。用含未知变换字段的工程检查保护模式。完整 Mac 应用内的工程测试仍待复核。
4. 在红底上移动并缩放蓝色叠层。media 测试对合成预览和 MP4 逐帧核对图层位置和遮挡。测试允许边缘存在数个像素的采样差异。Windows 的实时拖动使用独立暂停图层，播放和导出使用 FFmpeg 变换。高倍率细节、色彩、触控板及高分屏效果仍需实机比对。

### 4.1 文字与字幕

对照 Mac 的 Model/Project.swift、Model/Captions.swift、UI/InspectorView.swift、UI/TimelineCanvas.swift、UI/PreviewView.swift 和 Engine/CaptionRenderer.swift。

1. 用 Edit → Add Text 添加文字。Windows 的 Ctrl+T 已用于新建标签页，添加文字使用 Ctrl+Alt+T。用中文输入法在句中插字，测试多行、字号、字距、字体搜索、颜色、描边、阴影和画布拖动。Qt 模拟输入法组合事件检查焦点和光标，Windows 拼音候选框仍需真机验证。
2. 右键音频或带声音的视频，测试 Add Captions、取消分析、隐藏与移除。选择字幕块并用 Ctrl+Enter 修正，移动、修剪、分割、跨工程粘贴、撤销、保存和重开。检查逐词高亮、逐词显示、对齐、位置以及预览和 MP4 输出。
3. 使用 Swift 的 TextStyle、CaptionTrack 和 CaptionFix 声明验证工程读写。Windows 使用本地 Whisper Base Q5_1，按源文件分析并缓存。识别结果、断句和字体与 Mac 可能不同，跨系统或重建转写后须复核按时间匹配的修正。长录音和大量逐词高亮仍需性能实测。
4. 开发机运行 Qt 离屏测试并交叉编译 x64。实机需测试中文安装路径、升级、卸载、Windows 缩放和两端同素材对照。当前未验收像素级一致性。

### 4.2–4.5 编辑和输出

对照 Mac 的 Model/SpeedRamp.swift、Model/EditorModel.swift、Model/ColorGrade.swift、UI/InspectorView.swift、UI/SettingsView.swift、UI/ExportSheet.swift、Engine/TimelineCompositor.swift、Engine/Exporter.swift 和 Engine/FCPXMLExporter.swift。

1. **4.2 变速与定格**　选择关联的音视频，验证 50% 慢放、第 59 帧分割、倒放、四点变速曲线、两秒定格、修剪和撤销。保存再打开，检查声音与画面都从 29.5 个源帧的位置接续。长片倒放的内存占用、变速曲线下的音画同步仍需实测。
2. **4.3 转场与遮罩**　在相邻视频上切换叠化、黑场和擦除。检查余量不足时的时长变化。测试纯色、绿幕、蓝幕、投影、画布上的遮罩拖动、羽化与反选。
3. **4.4 调色与声音**　检查器顶部的 + 添加效果，⋮ 管理整组属性。各效果可单独复制、粘贴、重置和移除。验证八种风格、色轮、色阶、分色相调节、外部 .cube、音频均衡器、四种淡化曲线和轨道避让。跨设备测试时同时复制 LUT 文件并复核路径。
4. **4.5 输出**　测试选区、竖屏、方形、4:5 和拖动取景。对照 H.264、HEVC、48 kHz 24 位 WAV 与响度设置。在 Settings → General → Export 启用 FCPXML timeline 后测试 XML。XML 以源文件为引用，变速曲线按分段直线近似，不包含全部渲染效果。仍需在 Final Cut Pro 和 DaVinci Resolve 中验证导入。
5. **实机待验**　自动编码在 Windows 依次尝试 NVENC、QSV、AMF 和 CPU。合成使用 CPU，预览使用 SDR 代理。使用支持 HDR 的屏幕复核 10 位 HLG 输出，并在不同显卡上对照软件编码结果。离屏测试和码流标记检查不能验证实际颜色或硬件性能。

### Dev 0.4.5 本地复核记录

- macOS 上的 Qt 原生构建通过 9 组 CTest，100%、125%、150%、200% 四档离屏交互测试均通过。Windows x64 主程序及测试程序通过交叉编译。解包后核对了 168 个文件和卸载清单。Windows 安装、卸载、显卡驱动和高分屏操作仍待实机验收。
- 附带独立的 `GhostCut-Phase4-Sample.zip`。完整解压后打开 `Phase4.ghostcut`，保留同目录的 `Motion.mp4`。前两秒为正常速度，中间四秒为黑白半速，最后两秒为冷色倒放，两处切点经过黑场。
- 样例工程已移到不同目录重新加载，确认没有离线素材。导出 `Reference.mp4` 得到 640 × 360、30 fps、240 帧的 H.264 视频和 AAC 音轨。可以将 Windows 的导出与随附参考片按时间点对照。

### 5 防抖与音频分离

- 以 Mac 版 CameraPath.swift、Perspective.swift、TranslationStabilizer.swift、AudioSeparation.swift、InspectorView.swift、TimelineCanvas.swift 为基准。两端共用 MotionTracker.cpp 和 OptimalPath.hpp。Windows 通过 FFmpeg 渲染，Mac 通过 Core Image 渲染。
- analysis 测试使用已知平移的静态图案，对照三种模式导出后的帧间亮度差。另测批量处理、取消、撤销、关键帧、裁剪提示、分割、缓存、重开和输出。带 BandIt 模型时额外验证人声与背景差异、原声还原、等待分离后导出、倒放和拆分。
- Windows 真机仍需用同一组手持素材复核旋转、变帧率、快速摇镜、暗光、4K 与 HDR。验证多标签页同时处理、低磁盘空间、长片内存和耗时，检查分离边缘及剪辑点的音画同步。开发阶段未制作新版安装包。

## Phase 6 至 7 · AI 与自动化

对照 Mac 的 `MCPServer.swift`、`MCPTools.swift`、`StabilizationTools.swift`、`ExternalMCPSetup.swift`、`AgentPresence.swift` 和 `MagicPopover.swift`。

- Windows 使用独立的 stdio 桥接进程和限当前用户的本地管道。五个客户端配置默认关闭。通过复制或另存接入，连接名取自配置，无法验证客户端实际使用的模型。
- 0.7.4 完整构建覆盖 50 个 Mac 工具及其输入字段，另有 15 个编辑器工具。效果、识别质量和平台显示仍需对照。
- 已接入客户端配置、应用内指令和草稿审核。Windows 仅保留五个外部客户端，Mac 保留 Local。需在 Windows 实机逐一验证各客户端的配置导入、重启、连接和断开。
- 回归测试见 `Tests/agents.cpp` 和 `Tests/ui.cpp`，覆盖双进程通信、配置撤销、版本冲突、跨标签页隔离、剪辑、撤销、音频分离模式切换、防抖和界面光标。测试使用临时配置和生成的媒体。

## Phase 7 首轮验收 · Dev 0.7.0

- 在 Qt 原生测试程序运行 `agents`，从真实 stdio 桥接进程获取 `tools/list`。所有平台的 `mcp_reference` 核对工具名、功能映射和调用用例。macOS 额外编译 Swift 工具声明，对比已开放字段的类型、枚举、顶层必填项及只读标记。如有未开放字段，测试会报错。语义、默认值及返回格式仍需实测。
- 新增 `set_speed_ramp`、`note_media`、`search_media` 和 `save_project`。搜索覆盖文件名、手动笔记和已有转录，尚未移植视觉内容识别。笔记在本机单独保存。已有工程保存沿用外部文件冲突检查。变速曲线使用源文件秒数，视频和关联音频一起变速。批量标题样式和 HDR 序列调整支持单步撤销。
- 使用 `GC_ACCEPTANCE=ON` 复核四种界面缩放下的输入、缩放、选区、标记、字幕和导出界面。模拟显示缩放只能检查 Qt 控件和事件，Windows 原生菜单、字体和物理显示器仍需单独验收。
- `uhd_delivery` 使用一秒的 3840 × 2160、25 fps 合成视频，在第 10 帧（从零计）切开。检查 960 × 540 代理和 4K 导出的尺寸、帧率、帧数、每帧亮度和同期 48 kHz 音频。第 10 至 14 帧同时有白色画面和声音。长片、4K 硬件编码和 HDR 实际显示保留在实机测试清单。
- Windows 构建脚本默认生成测试报告。版本取自 CMake。Windows 的 `windows_runtime` 检查三个 EXE 与两个运行库的 x64 架构和编译用户主目录路径，以及本地模型是否存在。后续显式选择打包时，安装文件清单包含 MCP 桥、分离进程、模型和运行库。升级和卸载增加进程占用检查。尚未生成 0.7.0 安装包，也未验证这些操作。

## Phase 7 媒体工具验收 · Dev 0.7.1

- `import_media` 导入本地文件或目录。通过 `download_media` 获取音频前，编辑器会显示发起连接、网址、来源页和许可，用户同意后才发送 HTTPS 请求。自动测试覆盖非法协议、拒绝和等待期间本地修改。成功下载、许可记录和 Windows 网络环境仍需实测。
- `look_at_media` 提供图片或带时间的联系表，`get_frame` 从时间轴预览取帧。二者不会主动移动播放头。测试会解码桥接进程返回的图像并检查尺寸。
- `analyze_media` 按清晰度、亮度、色彩和运动评分，音频按能量变化估计节拍。`auto_edit` 从每个可用画面源选择一个片段、添加标题，并在检测到节拍时配乐。测试使用 120 BPM 合成音频，检查自动剪辑和单步撤销。人脸识别、文档识别和真实运镜下的选段质量尚未对齐。
- `set_captions` 复用本地转录，支持按时间更正、样式和移除。测试检查语音识别、无效更正回滚，以及批量标题的描边、阴影、字距与撤销。切换工程或本地修改后，旧的自动剪辑和字幕分析不能提交到新状态。
- `export` 复用现有导出流程。测试在临时目录生成 MP4 和 WAV，检查非法路径和完成状态。0.7.1 的 `export_status` 只记录最近一项任务，0.7.2 起保留最近 100 项。
- 本阶段只开发和测试，未打包或安装。交叉编译和文件检查无法替代 Windows 11 真机与第三方客户端联调。

## Phase 7.1 编辑器 MCP · Dev 0.7.2

- [编辑器功能映射](MCP_COVERAGE.md) 对应每个编辑命令、已注册快捷键和可写偏好设置。新增入口缺少映射或工具缺少调用用例时，`mcp_reference` 会报错。macOS 测试还将完整构建与 Swift 声明递归比较。
- 工具可操作组合与关联、跨标签复制、绘图层与选区、动画、调色、遮罩、均衡器、音轨避让、素材重连及预览设置。导出历史最多保留当前工程最近 100 项。防抖报告包含已处理、已应用、缓存命中和失败的片段。
- Windows 的旧式人声隔离强度使用原声与 BandIt 分离人声混合。相同强度下两端听感需用实际素材比较。第三方客户端与 Windows 真机联调保留在实机验收清单。

## Phase 7.2 · Dev 0.7.3

- 对照 Mac 的 MagicPopover、MagicAgent、MagicHistory、MagicHandoff、MCPDraft 和 ExternalMCPSetup。面板宽 380，标签分两行三列。支持模型及推理力度、常用提示、最近 20 条工程指令和 @ 引用。Windows 使用已安装程序的图标或替代符号。
- Claude Code 和 Codex 使用独立进程和私有 MCP 连接。Gemini、Antigravity、DeepSeek Harness 增加桌面启动、草稿路由与手动选择程序。Antigravity 尝试预填指令，其他桌面交接使用剪贴板。Gemini 需要支持导入本地 MCP 的客户端，未加入 Gemini CLI。
- Windows 显式预览并确认应用草稿，允许放弃和整次撤销。当前不复现 Mac 的逐步剪辑动画。Local 复用离线自动剪辑，尚未支持本地自然语言模型。历史记录保存在工程中，放弃草稿不清除已发送的指令。
- `magic` 使用临时目录和替代客户端进程，经过实际的 stdio 桥接、FFmpeg 预览和工程保存。验证配置冲突保护、草稿隔离、取消、项目切换、一步撤销、其他连接继续访问原工程和本地自动剪辑。未验证真实账号、商店版安装路径、Windows 协议注册及不同客户端版本兼容性。


## Phase 7.3 · Dev 0.7.4

- Windows 的 Magic 面板已移除 Local 和对应启动路径。第一行提供 Claude 和 ChatGPT，第二行提供 Gemini、Antigravity 和 DeepSeek。旧版保存的 Local 标签回退到 Claude。Mac 版保留原有设置。
- 三个桌面客户端支持空白请求直接打开。有指令时选择 Start draft，面板显示 MCP 连接状态，可重新复制请求或打开客户端。启动失败不会覆盖剪贴板。应用程序启动和 MCP 交接使用替代程序测试，仍需 Windows 实机验证。
- 素材搜索和 MCP 共用本地画面索引。CLIP 按固定中英文词表识别场景，YuNet 检测人脸是否出现。抽样时间、标签和文档判断缓存在工程外。短暂动作、复杂画面和未收录的主题可能无法命中。
- MCP 的自动剪辑使用规则解析部分中英文参数。保留原有无参数调用。视觉测试采用 OpenCV 自带的水果、人像和文字样图，MCP 测试使用合成影音素材。

## Phase 7.4 · Dev 0.7.5

- 预览区和时间轴沿用原有交互。符合条件的单段 SDR 原片可直接播放，位置、缩放和防抖投影按视频帧时间更新。多段素材在后台生成预览时可暂停查看简单图层。
- 简单时间线按约 8 秒分段，分界需对齐 48 kHz 音频采样点。倒放缩短分段以降低解码占用。保留转场两侧的素材和关联音频，字幕及自动压低音量等跨段效果沿用完整合成。
- 测试用 17 秒、25 fps 的同步闪光与音频脉冲检查分段、倒放和 52 个音视频片段的实际导出。另测改动与撤销时的缓存命中、区间裁切、静音、取消、透视投影和 500 个切片的分段计划。
- Windows 实机仍需对照 Mac 检查 4K 长片的首帧等待、丢帧、显存、临时磁盘、不同显卡编码回退及预览与导出画面。软件渲染测试和 x64 交叉编译无法验证显卡驱动表现。

## Phase 7.5 · Dev 0.7.6

- **全量快捷键与菜单对齐**：补齐剩余 5 项 Mac 快捷键（`Add Dissolve` `Ctrl+D`、`Freeze Frame` `Alt+F`、`Reverse` `Alt+R`、`Copy Grade` `Ctrl+Shift+C`、`Paste Grade` `Ctrl+Shift+V`），Windows 已接入全部 **51/51** 项 Mac 快捷键；顶栏补齐 `Clip`、`Mark`、`View` 菜单，检查器 `⋮` 菜单补齐 `Copy Grade` / `Paste Grade`。
- **补齐剩余编辑器操作**：新增 `Add Dissolve`（按播放头最近选中切点添加叠化）、`Even Out Audio Levels`（基于 `volumedetect` 归一化至 `-20 dB`，支持单步撤销）、`Clear All Markers` 与跨轨道 `Close All Gaps`。
- **消除 Mac 工程只读保护触发项**：原生支持 Mac 旧版 `reversedFrom` 倒放来源记录（读写保留、跨标签复制粘贴、再次倒放还原原始素材并支持撤销）；兼容显式 `null` 变换/转场字段、对象形式或含已删除素材 ID 的 `captionFixes` 及失效 `duckUnder` 轨道引用；仅对真正未知的未来变换字段、未知转场、无效防抖数据或同帧冲突标记保留保护模式。
- **Settings 与 MCP 细节对齐**：设置窗口新增 **Magic** 分页（管理 5 个外部 AI 客户端连接与配置复制，无 Windows `Local`）；`set_preferences.settings_page` 支持 `"magic"`；`set_shortcut` 支持 `{"action":"all","shortcut":"default"}` 一键恢复全部默认快捷键；新增操作同步接入 `selection_action`（`add_dissolve`、`even_out_levels`）、`track_action`（`track="all"` 跨轨道 `close_all_gaps`）与 `delete_markers.all`。
- **待实机验证**：Windows 11 真机菜单/快捷键/触控板与 Mac 逐像素对照、HDR 真实显示与调色一致性（Phase 7.6）、真实 Mac App 双向工程往返（Phase 7.7）以及 5 个真实 AI 客户端联调（Phase 7.8）。

## Phase 7.6 · Dev 0.7.7

- **真实 10 位 HLG 预览**：HDR 序列启用 10 位 Rec.2020 HLG HEVC 预览（`yuv420p10le` / `arib-std-b67` / `bt2020`），修复分段预览漏传 `hdr` 状态的问题，并在缺乏 10 位 HEVC 能力时自动回退 SDR 代理；`previewInfo` 同步暴露 `hdr_preview` 与 `color_space` 字段。
- **调色与色调映射对齐 Mac**：[Grade.cpp](App/Grade.cpp) 对齐 Mac `ClipEffects.swift` 与 `SourceColor.swift`——调整渲染管线顺序为 `Grade → Hue/Saturation → Levels`，改用 33³ 3D LUT（保持中性灰精确节点）、支持最大 256³ `.cube` LUT、统一 15°–45° 色相区间权重与 Photoshop 式饱和度/亮度叠加（中性灰不受 Reds 偏移影响），并采用 Mac 标定曲线（`0.317 × y^0.88 + 0.0143` + `0.88` 饱和度收敛 + `0.85` 高光滚降）进行 HLG/PQ 到 SDR 色调映射。
- **导出色彩信令完整化**：SDR 导出与预览显式写入 `bt709` 色彩原色/传递函数/矩阵与 `tv` 范围标记，HDR 导出在硬件和软件编码下统一写入 `bt2020` / `arib-std-b67` / `bt2020nc` / `tv` 标记。
- **FCPXML 1.10 结构完全对齐 Mac**：[Interchange.cpp](App/Interchange.cpp) 按 Mac `FCPXMLExporter.swift` 重写——V1 作为主故事线 `<spine>`、同步关联音视频合并为单一 `<asset-clip>` 避免双轨重音、V2+ 与独立音频按片段局部偏移挂载为连接片段、补齐 `<transition>` / 独立素材 `<format>` / 音频声道采样率属性 / 标题 `fontColor` / 静音 `-96dB` / 约分有理数时间，同时保留选区导出与变速曲线分段 `<timeMap>`。
- **实机待验**：Windows 11 物理 HDR 显示器上的实际亮度/色域呈现、NVIDIA/Intel/AMD 10 位 HEVC 硬件编码表现，以及导出 `.fcpxml` 在 Final Cut Pro 与 DaVinci Resolve 中的真实导入验收。

## Phase 7.7 · Dev 0.7.8

- **消除 Windows → Mac Swift 解码隐患**：修复 [Typeset.cpp](App/Typeset.cpp) 中点号嵌套路径写入非 `shadow`/`outline` 字段（如 `shifts.master.saturation`）时混入多余键导致 Mac Swift `JSONDecoder` 报错的问题；[Project.cpp](App/Project.cpp) 保存时对 `mask`、`greenScreen`、`dropShadow`、`levels`、`eq` 与 `hueSaturation.shifts` 自动补齐 Swift 必填字段，并在 `grade.look` 为空时移除该键以对应 Mac 的 `nil`。
- **跨平台目录、隐藏媒体与外部 LUT 迁移**：双端（Windows [Project.cpp](App/Project.cpp) 与 Mac `GhostCut/Model/Project.swift`）在解析 `relativePath` 时统一兼容 `\` 与 `/` 分隔符；当引用目录随工程跨平台移动时，自动重映射 `hiddenMedia` 路径前缀以防已隐藏素材重现；外部 `.cube` LUT 保存时自动写入 `lookRelativePath`，跨设备移动工程目录时自动重连。
- **完整双向往返测试**：扩展 [mac_roundtrip.py](Tests/mac_roundtrip.py) 与 [project.cpp](Tests/project.cpp) 覆盖 **Mac → Windows 编辑 → Mac Swift 解码 → Windows 重开** 全闭环（含音轨避让 `duckUnder`、Magic 历史 `magicHistory`、`reversedFrom`、Windows 新建富工程含 HDR/标题/纯色/遮罩/阴影/点号 `Hue/Saturation`/清空 `look`/均衡器，以及跨系统目录移动 + 反斜杠 `relativePath` + `hiddenMedia` + `.cube` LUT 重连）。

## Phase 7.8 · Dev 0.7.9

- **5 个外部 AI 客户端配置与桥接加固**：
  - [AgentHub.cpp](App/AgentHub.cpp) 为 Codex (`~/.codex/config.toml`) 补齐 `startup_timeout_sec = 30` 与 `tool_timeout_sec = 300`（对齐 Mac `AgentConnect.swift`，防止长导出/分析/防抖/音频分离超时）；拦截同客户端第二会话污染进行中的私有 `magic_draft`。
  - [MagicConfig.cpp](App/MagicConfig.cpp) 支持剥离 Windows 常见的 UTF-8 BOM 并保留原有 `\r\n` 换行符；在保持外部冲突条目严格只读的前提下，支持按唯一 `ghostcut-dev-<token>` 平滑修复应用目录迁移或旧版块升级；拒绝含非法 JSON / NUL 字节的损坏配置。
  - [McpBridge.cpp](App/McpBridge.cpp) 兼容 Windows CRLF 结尾的 stdio JSON-RPC 帧，并增加本地命名管道短时重试以应对并发启动竞争。
  - [SettingsPanel.qml](UI/SettingsPanel.qml) 的 **Magic** 分页补齐 5 个外部客户端（Claude、ChatGPT、Gemini、Antigravity、DeepSeek，无 Windows `Local`、无 Gemini CLI）引导说明、Gemini 的 `Show File` 按钮及活跃会话栏。
- **全量 5 端深度集成测试**：扩展 [magic.cpp](Tests/magic.cpp) 与 [agents.cpp](Tests/agents.cpp)，在隔离临时目录（含中文与单引号路径 `演示's 工程`）内覆盖全部 5 端 `.before-ghostcut-dev` 备份保留、UTF-8 BOM + CRLF 保留、路径迁移/旧块升级恢复、JSON/TOML/YAML 外部冲突与损坏文件拦截、5 路真实 `ghostcut-mcp` 并发握手与独立光标归属、CRLF 帧解析、单端断开隔离与草稿会话隔离。
- **待实机验证**：Phase 8 Windows 11 真机上与真实安装的 Claude Desktop / Claude Code / ChatGPT (Codex) / Gemini / Antigravity / DeepSeek Harness 账号联调。

## Phase 7.9 · Dev 0.7.10（Phase 7 收官）

- **自动更新与版本管理（[Updates.h](App/Updates.h) / [Updates.cpp](App/Updates.cpp)）**：
  - 支持 Sparkle `appcast.xml`（自动按 `sparkle:os` 过滤 Windows x64，跳过 macOS 条目）与 GitHub Releases JSON 解析；严格校验 `https://`（拒绝 HTTP / 非法重定向 / 带凭据链接），支持 SemVer 及预发布号比较、2 MiB 响应上限、10 秒超时与上次检查时间持久化。
  - 永不静默下载或执行安装器，检测到新版本后提供直达 GitHub Release/安装包的浏览器入口；正常交互启动时若开启自动检查且距上次检查超过 24 小时，延迟 8 秒后台静默检查（`--smoke` / `--open` 与测试模式禁用）。
- **设置完整化与关于弹窗（[SettingsPanel.qml](UI/SettingsPanel.qml) / [Main.qml](UI/Main.qml)）**：
  - 设置窗口补齐 **Updates** 分页，与 Mac `SettingsView.swift` 四页结构完全对齐（`General` / `Shortcuts` / `Magic` / `Updates`），展示当前版本、上次检查时间、自动检查开关（持久化至 `workspace.json` 并接入 MCP `set_preferences.auto_check_updates` 与 `settings_page="updates"`）、手动检查按钮与 GitHub Releases 链接。
  - `File` 菜单新增 **Check for Updates…** 与 **About GhostCut** 对话框（展示版本号与 FFmpeg / Qt 6.8.3 / OpenCV / whisper.cpp / ONNX Runtime / BandIt v2 / CLIP / YuNet 第三方开源声明）。
- **Windows 代码签名与打包/安装/卸载就绪（[build.ps1](Packaging/build.ps1) / [Setup.nsi](Packaging/Setup.nsi) / [installer.ps1](Tests/installer.ps1)）**：
  - `build.ps1` 增加 `windows_runtime.py` 门禁、可选 Authenticode 签名钩子（通过 `GHOSTCUT_SIGN_PFX` / `GHOSTCUT_SIGN_THUMBPRINT` / `GHOSTCUT_SIGN_CMD` 启用，对 `GhostCutDev.exe`、`ghostcut-mcp.exe`、`gc-separate.exe` 和 Setup `.exe` 签名并校验，默认不打包）及 `.sha256` 校验文件生成。
  - `Setup.nsi` 补齐 ARP `URLInfoAbout` / `URLUpdateInfo` 元数据；`installer.ps1` 补全视觉模型（`vision.onnx` / `face.onnx` / `labels.json`）与完整许可证清单检查，并验证升级与卸载过程不删除 `%LOCALAPPDATA%\GhostCut\GhostCut Windows Dev` 用户数据。
  - 新增 `packaging_check` CTest，持续校验版本号同步、打包与安装测试清单一致性、NSIS 安全约束与第三方声明完整性。
- **Phase 8 物理 Windows 11 实机验收清单（进入实机阶段执行）**：
  1. NVIDIA / Intel / AMD 实机 GPU 驱动下 4K/长片硬件编码、10-bit HLG HDR 显示器画面与色准实测；
  2. 真实 100%/125%/150%/200% DPI 物理屏幕、拼音输入法候选框、触控板手势与 Mac 成对截图比对；
  3. 真实安装的 Claude / ChatGPT (Codex) / Gemini / Antigravity / DeepSeek Harness 账号联调与草稿工作流；
  4. Final Cut Pro 与 DaVinci Resolve 导入导出 `.fcpxml`，以及真实 Mac App ↔ Windows 工程互开；
  5. 洁净 Windows 11 实机运行签名打包后的 `Setup.exe` 与 `installer.ps1`（安装、文件关联双击打开、覆盖升级、卸载与用户数据保留）。

## Phase 9 · Dev 0.9.0（预览与合成性能优化）

- **并行分段代理渲染池（[Preview.cpp](App/Preview.cpp)）**：多段 8 秒代理从单进程串行升级为 2～4 路有界并行 FFmpeg Worker 池，按并发数分配 `-threads` 避免核心抖动，命中缓存的段 O(1) 跳过，并安全处理相同内容哈希段的并发重命名与编码器回退；`previewInfo` 暴露 `parallel_workers`。
- **无状态视觉特效与静态变换分段化**：无关键帧的静态 `Transform` 与逐帧无状态视觉特效（`grade`、`hueSaturation`、`levels`、`mask`、`greenScreen`、`dropShadow`）现支持按 8 秒分段并行渲染与段级缓存复用，音频 EQ/淡化/防抖/关键帧/转场保持不可拆以保证时序正确性。
- **零延迟直放扩展（`preview::DirectPlan` + [Main.qml](UI/Main.qml)）**：单段裁剪片段（`in ≥ 0`）、衰减音量（`≤ 0 dB`）与静音轨道均保持原片 0ms 直放（由播放器偏移源时间并实时控制 `AudioOutput` 音量与静音）。
- **快速缩放、帧拷贝去重与实时交互层（[Media.cpp](App/Media.cpp) / [FrameView.h](App/FrameView.h) / [CanvasTools.qml](UI/CanvasTools.qml)）**：预览缩放启用 `fast_bilinear`（导出保持完整质量）；`FrameView` 跳过同时间戳重复 `toImage()`；拖动遮罩手柄实时渲染 60fps 遮罩外暗化区，GPU RHI 下按需启用 `MultiEffect` 实时基础调色近似（软件后端自动跳过且零警告）。

## 多工程后台编辑 · Phase 4

- 对照 Mac 的 `MCPWorkspace.swift`、`ProjectAgents.swift`、`ProjectAgentsView.swift` 和 `TabStrip.swift`。Windows 增加六个工程工具、按工程隔离的写入权限与历史、后台取帧与任务、标签页活动、Project Agents 面板、独立停止与恢复、关闭确认。操作说明见[多工程后台编辑](../docs/MCP-Workspace.md)。
- `mac_reference` 同步面板宽度和 Agent 颜色。`mcp_reference` 核对 56 个同名工具与 15 个 Windows 编辑器工具。`workspace` 使用三个独立 stdio 进程和临时工程，检查并发编辑、切换标签页、误写拦截、撤销、保存、同名导出、单独取消、关闭与断连。
- 已在 macOS 上运行 Qt 测试并交叉编译 Windows x64。Windows 11 实机仍需核对字体、缩放、真实客户端连接和长时间并发任务。Magic 私有草稿仍按原流程单独审核。
