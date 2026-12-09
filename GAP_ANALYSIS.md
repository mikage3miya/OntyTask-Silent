# Stream Deck 离线版功能差异

基准为 v0.2.0 / `30c2c06`。下表中的已验证项仅覆盖开发机和所列场景，验收步骤见 [人工测试计划](docs/MANUAL_TEST_PLAN.md)。

| 分类 | 功能 | 证据或缺口 |
|---|---|---|
| Already implemented | Release x64 命令行构建与常规启动 | MSBuild 成功，Windows 子系统、静态 CRT；原版在独立目录启动并完成 CLI 测试。 |
| Already implemented | 单实例未运行时，按路径加载、播放、关闭 | 使用包含日文、中文和空格的相对文件名，指定工作目录。零位移宏完成后进程返回 0；INI 中的速度和循环数与 CLI 一致。 |
| Already implemented | 本机 IPC 转发 | 第二个进程成功将命令交给已有 GUI；实测发现接收端优先级和退出范围均需修正。 |
| Implemented but needs verification | 物理键盘、组合键、按住时间与宏控制热键 | 有低级钩子、VK/extended 字段及事件间隔；实体键盘、数字小键盘和中日文输入环境待验。 |
| Implemented but needs verification | 左右中键、侧键、纵滚、点击、双击和拖拽 | 有对应录制/播放分支；需对实际录制、保存、重开、回放四步联合验证。 |
| Implemented but needs verification | 高精度计时、速度和循环 | 有累计截止时间和循环间等待，已验证 CLI 设置落盘。回放精度、长序列漂移及高倍率仍待测。 |
| Implemented but needs verification | 普通用户、多个显示器和 DPI、目标系统接收输入 | manifest 为 asInvoker，并声明 PerMonitorV2；负坐标、跨屏、权限差异、业务窗口实际响应及实体 Stream Deck 均待验。 |
| Requires modification | 全局紧停、异常清理和输入错误报告 | 长事件等待不可打断，紧停可全部禁用；普通键、左右修饰键和 Win 键清理不完整，旧输入 API 无逐事件成功反馈。 |
| Requires modification | 忙碌拒绝和一次性执行 | IPC 先加载再切换状态，失败可播放旧宏，连点器模式可误启动连点，close-after 可关掉已有 GUI。 |
| Requires modification | 冷/热启动一致的 CLI | 统一覆盖顺序、相对路径解析、有限数值校验、明确忙碌和失败退出码，阻止未指定文件时播放旧宏。 |
| Requires modification | 完全离线与便携 | 自动/手动检查更新、浏览器外链、已有安装时自动复制及注册表写入须处理。最近文件路径和 GUI 设置不应由无界面执行器写入。 |
| Requires modification | `.onty` 校验、兼容及安全保存 | 版本、必填字段、事件/路径上限与文件完整性需严格校验；保留旧格式读取，以原子替换保护既有文件。 |
| Requires modification | 按键重复与物理按键、水平滚轮、绝对坐标 | 按住时过滤重复 down、重新推导扫描码；横滚变纵滚；绝对原点和移动/滚轮序列化存在损失。 |
| Requires modification | 录制期间的输入捕获、隐私提示 | 有可见录制状态和注入过滤，Raw Input 注册生命周期及部分钩子失败处理需改善；增加敏感内容提示。 |
| Requires modification | 快捷方式生成与迁移 | 现有 COM 导出写桌面，只传路径。扩展为可选择位置并封装播放参数，重新生成可用于目录迁移。 |
| Missing | 真正无界面、无托盘、无焦点抢占的执行入口 | 当前总是初始化 GUI；设计取舍见 [开发记录](DEVELOPMENT_STATUS.md)。 |
| Missing | 按事件插入、删除、修改及排序；Current Cursor 与窗口相对坐标模式 | 当前可调全局播放设置并手动编辑 JSON。窗口相对模式需要定义客户区和匹配目标。 |
| Missing | 可配置目标窗口校验、执行前等待毫秒数 CLI、只校验、本地错误诊断 | HUD 的权限提示和 GUI 倒计时不能满足这些接口。日志仅记录错误类别、事件序号等非敏感诊断信息。 |
| Not required | 自研 Stream Deck 插件、新宏格式、CMake 迁移、IME 自动恢复 | 现有 MSBuild、可读宏文件与原生 System → Open 满足开发路线。连点器和安装器不属于单次播放路径。 |
