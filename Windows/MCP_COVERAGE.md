# GhostCut Windows 1.4.4 编辑器与 MCP

完整构建提供 56 个 Mac 同名工具和 15 个 Windows 编辑器工具。时间以秒计，动画时间从片段起点起算。先调用 `get_project` 获取目标工程、片段 ID、选区和当前版本。更换目标工程或其他人改动目标时间轴后，重新读取工程。若其他客户端或用户只改变了选区，依赖选区的命令会拒绝执行。可通过 `get_project` 确认新选区，或用 `select_clips` 重新指定目标。

通过 `list_projects` 查询工程，用 `open_project` 后台打开或用 `bind_project` 绑定已有工程。`get_project_status` 返回任务和停止状态。`unbind_project` 解除绑定，`activate_project` 主动切换标签页。共享连接可逐次指定 `project_id`。Project Agents 面板中的 Stop 和 Resume 由本机用户控制。参见[多工程后台编辑](../docs/MCP-Workspace.md)。

## Phase 7.4 预览状态

- `get_project` 的 `preview.status` 返回 `idle`、`building`、`ready` 或 `failed`。`direct_available` 表示工程满足原片直放条件，`hdr_preview` 与 `color_space`（`bt2020-hlg` / `bt709-sdr`）指示当前预览色彩管线。开始生成后可查看 `segments`、`completed`、`cache_hits` 和 `encoder`。生成过程中编码器可能因失败而切换。
- `get_editor_view` 的 `preview.direct` 表示时间轴播放器当前选择原片。`gpu_scene` 描述 Qt 场景图的渲染后端，无法据此判断硬件解码是否生效。`layer_preview` 表示内容适合在等待合成时按层预览，显示还取决于暂停状态和图层数。
- `playback` 可在直放可用时提前播放。`get_frame` 等合成画面请求仍需等待后台预览就绪。`inspect_timeline` 可按 `time` 查询视频层的 `projection`。九个数按行排列，坐标基于归一化素材画面，空数组表示无防抖投影。
- `export` 自动选择适用的分批渲染路径，继续用 `export_status` 查询进度。

## Magic 草稿

外部客户端已连接时，可以在一次调用中用 `magic_draft` 的 `{"action":"start"}` 发起草稿。先读取当前工程，启动成功后再调用 `get_project` 并确认 `magic_draft` 为真。从 Magic 输入指令后打开桌面客户端时，GhostCut 已为该配置启动草稿，跳过 start。用 `{"action":"status"}` 查询当前连接的目标。完成编辑后调用 `{"action":"review"}` 锁定草稿，回到 GhostCut 预览。

草稿期间同一客户端配置下的请求进入临时工程。其他配置仍访问原工程。草稿不提供保存、导出、管理客户端、读写外部文件配置等操作。应用、放弃、客户端授权和启动程序由本机用户控制。结束后请重新调用 `get_project`，后续普通编辑会作用于当前工程。

## 常用调用示例

先调用 `get_project`，用返回的真实片段 ID 替换示例中的 `clipA` 和 `clipB`。下表每行是一次独立的工具调用。使用组合和拖动示例时，先选择两个可编辑的片段。

| 操作 | 工具 | arguments |
| --- | --- | --- |
| 选择两个片段 | `select_clips` | `{"clip_ids":["clipA","clipB"]}` |
| 组合 | `selection_action` | `{"action":"group"}` |
| 只预览右移 1 秒 | `timeline_gesture` | `{"clip_id":"clipA","edge":"move","delta":1,"preview":true}` |
| 执行同一次移动 | `timeline_gesture` | `{"clip_id":"clipA","edge":"move","delta":1,"preview":false}` |
| 只保留背景声 | `set_effects` | `{"clip_id":"clipA","voice_isolation":{"mode":"background"}}` |
| 只保留人声 | `set_effects` | `{"clip_id":"clipA","voice_isolation":{"mode":"voice"}}` |
| 还原原声 | `set_effects` | `{"clip_id":"clipA","voice_isolation":{"mode":"original"}}` |
| 强制重新分析平移防抖 | `analyze_stabilization` | `{"clip_ids":["clipA"],"mode":"Translation","force":true}` |
| 查询防抖进度 | `get_stabilization_status` | `{}` |
| 调整预览缩放，100 表示适应窗口 | `set_editor_view` | `{"zoom":137}` |

音频分离接受音频片段 ID，也接受关联了音频的视频片段 ID。通过 `get_project` 查看音频片段的 `separation_status`。防抖使用视频片段 ID。后台分析完成后，先重新读取工程再继续编辑。

## 功能对照

下面的表由 `Tests/mcp_reference.py` 与编辑器头文件、快捷键和当前构建的 `tools/list` 交叉核对。客户端可以通过 `tools/list` 查阅参数类型、取值和各工具的用途。测试还会检查每个工具是否有桥接或窗口调用用例。该检查不代表每种参数组合都已在 Windows 实机验证。

| 编辑器入口 | 功能 | MCP 工具与参数 |
| --- | --- | --- |
| Editor.setRate Editor.setHDR Editor.frameSize | 序列帧率、动态范围和画幅 | set_sequence.width set_sequence.height set_sequence.fps set_sequence.hdr |
| Editor.match | 跟随素材尺寸和帧率 | media_action.action=match |
| Editor.acceptMatchPrompt | 保留当前序列设置 | media_action.action=keep_sequence |
| Editor.renameTrack | 轨道名称 | set_track.label |
| Editor.hasGap | 查询轨道空隙 | inspect_timeline.track |
| Editor.closeGaps | 关闭单个或全部空隙 | track_action.action=close_gap track_action.action=close_all_gaps |
| Editor.ripple | 波纹修剪两端 | selection_action.action=ripple_head selection_action.action=ripple_tail |
| Editor.range | 时间轴入出点 | set_in_out |
| Editor.effectAction | 添加、重置、复制、粘贴、移除检查器效果 | effect_section.action=add effect_section.action=remove effect_section.action=reset effect_section.action=copy effect_section.action=paste |
| Editor.properties | 整组属性与调色复制粘贴、重置与移除 | selection_action.action=copy_properties selection_action.action=paste_properties selection_action.action=copy_grade selection_action.action=paste_grade selection_action.action=reset_properties selection_action.action=remove_effects selection_action.action=remove_fades |
| Editor.duplicate | 复制片段 | duplicate_clip |
| Editor.importFolder Editor.importFiles | 导入素材和目录 | import_media |
| Editor.reloadFolder | 重新扫描素材目录 | media_action.action=reload |
| Editor.locate Editor.locateFolder | 重连文件或目录 | media_action.action=relink media_action.action=relink_folder |
| Editor.usage Editor.folderFor | 素材使用次数及目录 | inspect_timeline.asset_id |
| Editor.removeMedia | 从工程移除素材或引用目录 | media_action.action=remove |
| Editor.contents | 素材库浏览与筛选 | media_action.action=browse |
| Editor.nextFolderName Editor.createFolder Editor.renameFolder Editor.moveMediaToFolder Editor.moveFolderToFolder Editor.virtualFolders Editor.folderName Editor.parentFolder Editor.folderExists | 虚拟素材文件夹创建、重命名、移动与浏览 | media_action.action=browse |
| Editor.add Editor.dropPreview | 放置素材、插入、预览放置位置 | add_clip media_action.action=place media_action.action=preview_placement |
| Editor.trackAction | 轨道增删、锁定、隐藏、静音、独奏、增益和避让 | add_track set_track.locked set_track.hidden set_track.muted set_track.solo set_track.gain_db track_action.action=duck track_action.under track_action.gain_db track_action.action=delete |
| Editor.clipValue | 音量和音视频淡化 | set_audio.gain_db set_audio.fade_in set_audio.fade_out |
| Editor.toggleCaptions Editor.removeCaptionTrack Editor.setCaptionStyle Editor.setCaptionText | 生成、移除、修正与排版字幕 | set_captions.clip_ids set_captions.edit set_captions.remove set_captions.font |
| Editor.cancelSpeech | 取消语音识别 | job_action.action=cancel_speech |
| Editor.separate | 只保留人声、只保留背景或还原 | set_effects |
| Editor.stabilize | 平移、相似、透视、分析与重分析、强度曲线、开关与还原 | analyze_stabilization.force set_stabilization get_stabilization reset_stabilization |
| Editor.strengthKey | 读取指定时间的防抖强度 | inspect_timeline.clip_id |
| Editor.cancelAnalysis Editor.retryAnalysis | 取消防抖与分离、重试分离 | cancel_stabilization job_action.action=cancel_separation job_action.action=retry_separation |
| Editor.addTitle Editor.setTitle | 创建、编辑、摆放标题及样式 | add_title set_title_style |
| Editor.loadLook | 从本地加载 3D LUT | selection_action.action=load_lut |
| Editor.timing Editor.freezeFrame | 变速、速度曲线、倒放、定格 | set_speed set_speed_ramp reverse_clip freeze_frame |
| Editor.transition | 片头与片尾转场 | set_transition.out |
| Editor.addDissolve | 在播放头最近切点添加叠化 | selection_action.action=add_dissolve |
| Editor.evenOutLevels | 均衡音频响度 | selection_action.action=even_out_levels |
| Editor.effect | 调色、色轮、遮罩、色键、投影、均衡器、淡化曲线 | set_grade.shadows set_effects.drop_shadow set_effects.mask set_effects.green_screen set_effects.levels set_effects.hue_saturation set_effects.equalizer set_audio.fade_in_curve set_audio.fade_out_curve |
| Editor.addSolid | 纯色层及颜色 | add_solid set_solid_color |
| Editor.applyTransform Editor.layersAt | 画布变换、动画与当前可见图层 | set_transform inspect_timeline.time |
| Editor.updateMarker | 标记创建、更改与删除 | set_marker delete_markers |
| Editor.clearMarkers | 清除全部标记 | delete_markers.all |
| Editor.cut | 在指定帧分割 | split_clip |
| Editor.select Editor.pickWithin Editor.selectDirection | 多选、组内选择与轨道向左/向右全选 | select_clips.within_group |
| Editor.drag | 移动、修剪、吸附、插入与拖动预览 | timeline_gesture.preview |
| Editor.action | 编辑、编组、关联、删除和历史 | selection_action.action=group selection_action.action=ungroup selection_action.action=link selection_action.action=unlink delete_clips history |
| Workspace.bind | 编辑快捷键、恢复单项或全部默认值 | set_shortcut.action set_shortcut.shortcut |
| Workspace.copyClips Workspace.pasteClips | 跨标签页复制、剪切、粘贴 | selection_action.action=copy selection_action.action=cut selection_action.action=paste |
| Workspace.newTab Workspace.select Workspace.open Workspace.openRecent | 新建、打开、选择工程及按最近记录打开路径 | workspace_action.action=new workspace_action.action=open workspace_action.action=select get_workspace |
| Workspace.clearRecent | 清除最近项目 | workspace_action.action=clear_recent |
| Workspace.handle | 打开工程或导入素材 | workspace_action.action=open import_media |
| Workspace.save Workspace.closeTab Workspace.quit | 保存、另存、关闭与退出 | save_project workspace_action.action=save_as workspace_action.action=close workspace_action.action=close_others workspace_action.action=quit |
| Workspace.view Workspace.rememberView | 查看和设置预览倍率、源素材时间、工具栏开关、时间轴范围及视图 | get_editor_view set_editor_view.zoom set_editor_view.source_asset set_editor_view.source_time set_editor_view.show_sequence set_editor_view.left set_editor_view.top set_editor_view.rows set_editor_view.folder set_editor_view.query set_editor_view.panel |
| Workspace.setTheme Workspace.setAutosave Workspace.setFcpxmlEnabled Workspace.setPlayFromSkimmer Workspace.setSettingsPage Workspace.setListView Workspace.setSimpleTime Workspace.setAutoCheckUpdates | 编辑器设置 | set_preferences.theme set_preferences.autosave set_preferences.fcpxml_enabled set_preferences.play_from_skimmer set_preferences.settings_page set_preferences.list_view set_preferences.simple_time set_preferences.auto_check_updates |
| Editor.exportTo Editor.cancelExport | 视频、音频、FCPXML、硬件编码、导出状态与取消 | export.hardware export_status job_action.action=export_fcpxml job_action.action=cancel_export |
| Key.new Key.open Key.closeTab Key.saveAs Key.previousTab Key.nextTab | 工程与标签页 | workspace_action |
| Key.save | 保存 | save_project |
| Key.duplicate | 复制片段 | duplicate_clip |
| Key.copyProperties Key.pasteProperties Key.copyGrade Key.pasteGrade Key.addDissolve Key.rippleTrimStart Key.rippleTrimEnd Key.groupClips Key.ungroupClips | 编辑选区 | selection_action |
| Key.freezeFrame | 定格画面 | freeze_frame |
| Key.reverse | 倒放 | reverse_clip |
| Key.setIn Key.setOut Key.clearInOut | 编辑范围 | set_in_out.in set_in_out.out set_in_out.clear |
| Key.revealInMedia Key.stepBack Key.stepForward Key.previousEdit Key.nextEdit Key.goToStart Key.goToEnd | 定位与浏览 | set_editor_view.navigate=reveal_selected set_editor_view.navigate=previous_frame set_editor_view.navigate=next_frame set_editor_view.navigate=previous_edit set_editor_view.navigate=next_edit set_editor_view.navigate=start set_editor_view.navigate=end |
| Key.importMedia Key.export | 导入与导出 | import_media export |
| Key.playPause | 播放及暂停 | playback.action=play playback.action=pause |
| Key.undo Key.redo | 编辑历史 | history.action=undo history.action=redo |
| Key.split Key.detachAudio Key.delete Key.rippleDelete | 时间轴操作 | split_clip detach_audio delete_clips.ripple |
| Key.addText Key.addMarker | 标题和标记 | add_title set_marker |
| Key.snapping Key.skimming Key.sticky Key.audioScrubbing Key.loop Key.cutTool Key.selectTool Key.selectBackwardTool Key.selectForwardTool Key.fullScreenViewer Key.zoomToFit Key.zoomIn Key.zoomOut | 工具栏、预览和时间轴显示 | set_editor_view.snap set_editor_view.skim set_editor_view.sticky set_editor_view.audio set_editor_view.loop set_editor_view.blade set_editor_view.fullscreen set_editor_view.fit_timeline set_editor_view.scale |

另外，`download_media`、`look_at_media`、`analyze_media`、`get_frame`、`get_transcript`、`note_media`、`search_media` 与 `auto_edit` 用于自动化素材工作流。

`Workspace.combination` 转换物理按键，`Workspace.restore` 在启动时恢复会话。保存或放弃未保存修改的确认由 `Workspace.answer` 响应本机用户。关闭正在被 Agent 使用的工程还需本机用户通过 `Workspace.answerAgentClose` 确认。客户端连接授权、凭据和下载确认同样由本机用户控制。MCP 可打开 Magic 设置面板查看连接。音频分离依赖内置 BandIt，旧式隔离强度在 Windows 使用原声与分离人声的混合比例。

## 画面搜索和自动剪辑

Windows Magic 仅列出五个外部客户端。素材分析和自动剪辑仍作为 MCP 工具提供。使用 `analyze_media` 查看 `visual.samples` 中的时间和标签。用 `search_media` 的 `shows` 搜索画面、笔记和文件名，`said` 搜索已有转录。结果中的 `shows` 是命中画面的源文件秒数。每次最多新增 24 个文件的索引，`unindexed` 递减时可以重试。缺失和分析失败的素材计入 `unavailable`。

`auto_edit` 接受可选的 `prompt`。例如 `{"prompt":"精选 包含“水果” 竖屏 10秒 不要标题"}`。时长和镜头数受匹配素材限制。自动剪辑会替换时间轴，建议先建立草稿。已有剪辑仅请求调整画幅或色调时保留原有剪辑结构。
