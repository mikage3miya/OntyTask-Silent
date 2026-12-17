# OntyTask Silent

基于 [OntyTask](https://github.com/Agzes/OntyTask) 的 Windows x64 宏录制与播放工具。保留原有录制界面和 `.onty` 文件格式，增加适合 Stream Deck 和 Windows 快捷方式的一次性静默播放。

## 本项目的改动

| 功能 | 改动 |
| --- | --- |
| 静默播放 | `--play` 启动一次性执行，无主窗口、控制台或托盘图标，播放结束后自动退出。 |
| 快捷方式 | 录制器可导出或重建 Windows `.lnk`。快捷方式通过独立的 `OntyLaunch.exe` 启动播放，可用于 Stream Deck 原生 **System → Open**。 |
| 播放控制 | 支持速度、循环次数和启动延迟。播放、录制或连点器占用输入时，新播放请求会返回忙碌。 |
| 紧急停止 | **Ctrl+Alt+Esc** 可中断等待，停止后释放本次播放仍按下的键和鼠标按钮。 |
| 宏文件 | 加强格式校验和保存保护，记录扫描码、水平滚轮及更多鼠标坐标信息。 |
| 录制器 | [M4 工作区](docs/M4_WORKSPACE.md) 支持按步骤编辑、撤销、切换紧凑条，保留高级 JSON 编辑和当前光标位置播放。 |
| 窗口相对坐标 | 以目标窗口的客户区录制移动、点击、滚轮和拖拽。回放时重新计算屏幕位置，目标失焦或坐标不可用时停止。 |
| 离线便携 | 移除了联网更新和安装入口。程序可从本地目录直接运行。 |

## 快速使用

公开版首次启动默认使用英语。点击齿轮菜单中的 **Language → 日本語** 可切换到日语，也可选择简体中文、英语或俄语。语言选择保存在程序目录的 `OntyTask.ini` 中。

1. 将 `OntyTask.exe` 和 `OntyLaunch.exe` 放在同一目录。打开 `OntyTask.exe`，录制并保存宏。
2. 选择 **Export / rebuild Stream Deck shortcut**，按需填写速度、循环次数和启动延迟。移动部署目录后，可以选中旧的 `.lnk` 并覆盖重建。
3. 在 Stream Deck 中添加原生 **System → Open** 动作，选择该快捷方式。

也可直接从命令行调用。相对路径按调用者的当前工作目录解析。

```cmd
OntyTask.exe "C:\Macros\Example.onty" --play --speed 2 --repeat 3 --delay 500
OntyTask.exe "C:\Macros\Example.onty" --validate-only
```

`--delay` 的单位为毫秒。`--repeat` 也可写作 `--loop`。退出码包括 0（成功）、4（输入活动占用）、7（已取消）和 8（紧急停止快捷键不可用）。

**Edit macro events (JSON)** 支持插入、删除和重排事件。应用修改后保存宏。启用 **Play at current cursor** 后，播放保留事件顺序和延迟，点击及滚轮在当前光标位置执行，录下的移动和拖拽轨迹会跳过。

要录制窗口相对宏，在 **Recording target → Window-relative coordinates** 选择模式，然后让目标窗口取得焦点，用录制热键开始和结束。保存后，将目标窗口放在前台，用播放热键或 Stream Deck 启动。目标窗口可移动，窗口内容重新布局后应重新录制。**Desktop coordinates with target check** 保留桌面坐标，并允许单独切换播放时的失焦停止。退出码 5 表示目标窗口或坐标不可用。

带目标保护的宏使用 v3 格式。录制时保存进程文件名和窗口类，可在 JSON 中为 `target` 添加完整进程 `path` 或精确 `title`。旧版宏仍可加载。

跨窗口录制时选择 **Recording target → Multi-window recording**，再用 **Window targets...** 测试匹配、选择窗口和设置超时。录制器支持暂停后重新选择目标，静默播放失败时记录步骤和原因。详见 [多窗口宏](docs/MULTI_WINDOW.md)。

## 图像步骤（开发版）

**v5 现在会实际发送鼠标点击。** 只检查文件和资源时请用 `--validate-only`。GUI、静默播放和 OntyLaunch 支持图像点击、等待出现和等待消失。共享库位于程序旁的 `Templates`，普通宏无需模板库。仅支持已绑定、可见且 DPI 相符的客户区。无法确认目标时停止，不回退到旧坐标。详见 [M3 使用范围、退出码和实测](docs/M3_PLAYBACK.md)。

## 构建

在 Windows 上安装 Visual Studio 的 **使用 C++ 的桌面开发** 工作负载、MSVC v145、Windows SDK 以及 CMake 和 Ninja。首次构建请将 [OpenCV 4.10.0 源码 ZIP](https://codeload.github.com/opencv/opencv/zip/refs/tags/4.10.0) 放在开发机，运行下方第一行准备静态库。已有 `build/vision410/native` 时只运行 MSBuild。目标机不需要安装 OpenCV。

```powershell
./tests/opencv.ps1 -Zip .\opencv-4.10.0.zip
msbuild OntyTask.vcxproj /p:Configuration=Release /p:Platform=x64
```

两个 EXE 均位于 `bin/x64/`。Release 使用静态 C++ 运行库。

需要日语作为首次启动语言时，在上述命令后追加 `/p:LocalDistribution=true`。该版本输出到 `bin/x64/local/`。已有的语言设置优先于构建默认值。

## 许可证

本项目采用 [GPL-3.0](LICENSE)。原项目由 Agzes 创建，贡献者见 [CREDITS.md](CREDITS.md)。
