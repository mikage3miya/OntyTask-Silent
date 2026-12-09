# OntyTask Silent

基于 [OntyTask](https://github.com/Agzes/OntyTask) 的 Windows x64 宏录制与播放工具。保留原有录制界面和 `.onty` 文件格式，增加适合 Stream Deck 和 Windows 快捷方式的一次性静默播放。

## 本项目的改动

| 功能 | 改动 |
| --- | --- |
| 静默播放 | `--play` 启动一次性执行，无主窗口、控制台或托盘图标，播放结束后自动退出。 |
| 快捷方式 | 录制器可导出 Windows `.lnk`，直接用 Stream Deck 原生 **System → Open** 启动。 |
| 播放控制 | 支持速度、循环次数和启动延迟。播放、录制或连点器占用输入时，新播放请求会返回忙碌。 |
| 紧急停止 | **Ctrl+Alt+Esc** 可中断等待，停止后释放本次播放仍按下的键和鼠标按钮。 |
| 宏文件 | 加强格式校验和保存保护，记录扫描码、水平滚轮及更多鼠标坐标信息。 |
| 离线便携 | 移除了联网更新和安装入口。程序可从本地目录直接运行。 |

## 快速使用

1. 双击 `OntyTask.exe`，录制并保存一个 `.onty` 文件。
2. 在录制器的菜单中选择创建快捷方式，将链接保存为 `.lnk`。
3. 在 Stream Deck 中添加原生 **System → Open** 动作，选择该快捷方式。

也可直接从命令行调用。相对路径按调用者的当前工作目录解析。

```cmd
OntyTask.exe "C:\Macros\Example.onty" --play --speed 2 --repeat 3 --delay 500
OntyTask.exe "C:\Macros\Example.onty" --validate-only
```

`--delay` 的单位为毫秒。`--repeat` 也可写作 `--loop`。退出码包括 0（成功）、4（输入活动占用）、7（已取消）和 8（紧急停止快捷键不可用）。

## 构建

在 Windows 上安装 Visual Studio 的 **使用 C++ 的桌面开发** 工作负载、MSVC v145 和 Windows SDK。从仓库根目录在 Visual Studio Developer PowerShell 中运行：

```powershell
msbuild OntyTask.vcxproj /p:Configuration=Release /p:Platform=x64
```

生成的程序位于 `bin/x64/OntyTask.exe`。Release 使用静态 C++ 运行库。

## 许可证

本项目采用 [GPL-3.0](LICENSE)。原项目由 Agzes 创建，贡献者见 [CREDITS.md](CREDITS.md)。
