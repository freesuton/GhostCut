# 多工程后台编辑（macOS 和 Windows）

在 macOS 上打开 GhostCut Dev，在 Settings → Magic 连接客户端。刷新 MCP 工具后，选择 `ghostcut-dev`。如果同时安装了正式版，`ghostcut` 仍指向正式版。开发版使用本机端口 47921，正式版使用 47920。请用副本测试，避免在两个版本中同时修改同一份工程。

在 Windows 中，确保 `ghostcut-mcp.exe` 和 `GhostCut.exe` 位于同一目录，通过 Magic 配置各客户端。使用应用生成的本地 stdio 配置和服务名。一个桥接进程一次处理一条请求，并发执行长任务时请使用独立连接。

## 两个独立会话

1. 在编辑器中打开你自己要编辑的工程，留在这个标签页。
2. 让第一个 Agent 通过对应的 MCP 服务调用 `open_project`，传入第一个文件的绝对路径。让另一个 Agent 用另一个工程路径重复这步。已打开的工程也可以用 `list_projects` 查到 ID 后调用 `bind_project`。
3. 各自调用 `get_project`，检查返回的 `project_id` 和工程名称。只有明确调用 `activate_project` 才主动切换可见标签页。
4. 编辑完成后调用 `save_project`，再调用 `unbind_project`。原有自动保存设置仍然生效。未命名工程需要用户先在应用里另存。

同一个工程只允许一个会话持有写入权限。其他会话可读。当前写入未完成时，新的写入请求会返回忙碌错误。刷新工程状态后再试。断开连接或绑定闲置 15 分钟后，其他会话可以接管。过期的绑定、已关闭的工程和无效 ID 会返回错误。

## 多个对话共享一个 MCP 连接

不要在两个共享会话的对话里轮流绑定。每个对话调用 `open_project` 时传入 `"bind": false`，在随后的每次调用中传入自己的 `project_id`，包括读取、撤销、导出和保存。这个参数只覆盖一次调用。无绑定且未指定 ID 的旧客户端仍访问当前标签页。

| 工具 | 参数与用途 |
| --- | --- |
| `list_projects` | 列出打开的工程、路径、活动标签页和绑定 |
| `open_project` | `path` 为本机文件绝对路径，支持 .ghostcut、.room 和 .cutplay。已初始化的会话默认绑定 |
| `bind_project` | 用 `project_id` 绑定当前会话 |
| `get_project_status` | 返回当前目标、运行中的工具、素材加载、导出、防抖及分离状态 |
| `unbind_project` | 可传 `project_id` 校验当前绑定再释放 |
| `activate_project` | 用 `project_id` 显示标签页，保持原会话绑定 |

绑定的编辑直接写入目标时间线，支持独立撤销。后台播放器暂停，使用 `get_frame` 查看画面。应用内 Magic 草稿只访问自己的草稿。

Windows 的播放、编辑器视图和偏好设置操作要求目标可见。需要时先显式调用 `activate_project`。绑定或显式指定工程后，请使用上面的工程工具管理标签页，不能调用 `workspace_action`。Magic 私有草稿不提供这些工程管理工具，Windows 当前一次只能审核一个草稿。

## 查看和停止任务

- 标题栏的双人图标打开 **Project Agents**。点击工程名可切换标签页。时间轴工具栏只显示当前工程的活动。
- 标签页显示 Agent 名称和操作状态。对勾表示最近一次写入或单项后台任务完成，整个对话仍可能继续。导出、防抖和音频分离有可用进度时才显示百分比。多个任务在面板中分别列出。
- 切回工程后，可见范围内最近编辑的片段上会短暂显示 Agent 光标。光标使用片段坐标，随缩放和滚动更新，停留约 12 秒。它不会移动播放头或自动滚动时间轴。可在 Settings → Magic 的动画设置中关闭。
- **Stop** 会阻止当前工程的新 MCP 写入，取消正在执行的写入及其可取消的媒体任务。为其他导出共用的音频分离可继续。已完成的编辑保留，可用撤销恢复。查询仍然可用，其他工程和外部 AI 客户端继续运行。
- **Resume** 允许后续写入。已取消的操作需要重新发起。停止状态在当前打开的工程中生效，关闭后不写入工程文件。
- `get_project_status` 和 `list_projects` 提供 `agent_writes_stopped`。有活动时还提供 `agent_state`、`agent_name`、`agent_tool` 和可选的 `agent_progress`（0 到 1）。

## macOS 客户端重连

如果 AI 客户端还在运行时重启 GhostCut，通过 `GhostCut --mcp` 连接的客户端收到会话失效响应后会自动重新握手。未绑定的客户端可以直接重新读取 `get_project`。原先绑定的客户端需要用 `list_projects` 确认目标并重新绑定，或明确指定有效的 `project_id`。重连后先读取目标工程再编辑。旧 ID 失效时，从原工程重新发送 Magic 请求。连接中断时结果不明的写入不会自动重试。

升级前已运行的旧桥接程序需要在客户端重连一次。直接使用 HTTP 的客户端仍需自行处理会话失效并重新初始化。

## 回归测试

Windows 在已配置的 Qt 测试构建目录运行 `ctest -R workspace --output-on-failure`。设置环境变量 `GC_WORKSPACE_SCREENSHOT` 为可写的 PNG 路径可保存任务面板截图。

macOS 关闭 Dev 后，在仓库目录执行以下命令。脚本会启动独立测试进程，创建临时文件并检查前台工程内容，还会验证共享连接下的独立停止、导出取消、光标归属和恢复。加上 `--restart` 会保留客户端连接并重启测试应用，验证自动恢复和跨工程写入保护。加上 `--media` 会用 PATH 中的 FFmpeg 生成合成测试素材，额外检查后台防抖和人声分离。

```sh
python3 scripts/test-mcp-workspace.py "/Applications/GhostCut Dev.app" --media
```

本地测试新的 Mac 可执行文件时，可用 `scripts/stage-dev-mac.sh 可执行文件路径 34.41` 从已安装的 Dev 副本生成一个独立的签名测试包。脚本输出新路径。不要直接覆盖仍有 MCP 进程运行的应用包。
