# Sunshine / Moonlight 局域网串流

## 已完成的主机配置

- 通过 CachyOS 软件源安装 Sunshine，由 pacman 管理。
- Gamescope 已于 2026-10-09 按用户要求恢复 CachyOS 原版 `3.16.31-1`（`x86_64_v4`），替换本地键盘捕获补丁版 `3.16.31-1.1`。用户退出游戏后已重启现有 Sunshine 服务，并验证实际进程使用原版二进制、包文件校验通过、PipeWire 捕获节点正常。补丁源码和构建包仅保留作历史参考；未锁定版本，后续正常随 pacman 更新。
- 服务：`app-dev.lizardbyte.app.Sunshine.service`，随图形登录启动。
- 捕获按 Moonlight 入口选择：24 款已安装游戏各有直接启动入口，使用独立 Gamescope；`01 Steam Big Picture` 可选择进入大屏；`00 Desktop (KDE)` 直接使用 KWin 桌面。共用原 Sunshine 服务、端口与配对。
- 内部显示：2560×1440、90Hz，游戏看到 1440p 显示器；Gamescope 参数 `-r 90 --framerate-limit 90` 负责限帧。
- 2026-10-09 按用户要求，已从 `gamescope/run.py` 移除 `--steam`，关闭 Gamescope 的 Steam 集成模式。仍使用无头后端、1440p 渲染/捕获与 90 FPS 限制。
- 捕获输出同为 2560×1440：`-w 2560 -h 1440 -W 2560 -H 1440`，Gamescope 不再缩小画面。
- Moonlight 保持 1280×720/90 FPS；Sunshine 接收原生 1440p 画面，然后缩小并用 AMD VA-API 编码为客户端选择的分辨率（通常为 720p），客户端接收的仍是 720p 视频。缩小步骤由 Sunshine 完成，Gamescope 不缩小。
- 当前使用 PipeWire 内存帧 → AMD VA-API RAM 上传与 10-bit 转换；不是零拷贝。Gamescope 和游戏继续使用 NVIDIA 渲染。
- 编码：AMD 780M VA-API；HEVC Main10 已完成动态画面端到端验证，普通 HEVC 8-bit 亦可用。码率由 Moonlight 请求，不在服务端锁定。
- UPnP 自动端口映射关闭；管理网页仅允许本机访问。
- UFW 仅允许 `enp3s0` 上来自 `<LAN_SUBNET>` 的 TCP 47984、47989、48010 和 UDP 47998–48000。
- 应用入口：置顶的 `00 Desktop (KDE)`、`01 Steam Big Picture`，以及各款游戏。游戏入口使用普通后台 Steam 的 `-silent -applaunch APPID`，不进入 Steam 大屏。Moonlight 确认结束游戏/大屏应用时，会强制结束仍运行的串流游戏；普通会话切换仍要求先退出游戏。桌面入口直接显示当前 KDE 桌面。
- 原 `sunshine-stream-fps.service` 已停用、取消自启并移除单元文件，MangoHud 保持 `fps_limit=0`。
- 串流游戏仍使用 GameMode；串流会话中的游戏不再注入 MangoHud。桌面游戏继续原有 GameMode/MangoHud 设置。

## 自动锁屏与睡眠（2026-10-08）

- `~/.config/kscreenlockerrc`：先前配置为闲置 5 分钟自动锁屏；2026-10-08 排障时发现当前已改为 `Autolock=false`、`Timeout=0`，本次保留该现状。锁定后立即要求密码解锁；睡眠恢复后同样要求解锁。
- `~/.config/powerdevilrc`：接电时关闭闲置自动睡眠，合盖只锁屏，外接显示器时也执行。电池供电时恢复闲置 300 秒自动睡眠，低电量时为 120 秒；这两种模式下合盖睡眠，外接显示器时沿用 KDE 的合盖抑制。屏幕闲置 300 秒关闭，关闭前锁屏。手动睡眠及电池临界电量保护未禁用。
- `~/.config/gamemode.ini`：`inhibit_screensaver=0`，防止游戏启动后 GameMode 阻止 KDE 自动锁屏。其他应用仍可通过 KDE 的标准接口请求阻止闲置锁屏。
- 已调用 PowerDevil `refreshStatus`、ScreenSaver `org.kde.screensaver.configure` 和 GameMode `RefreshConfig`，无需重启 Steam 或 Sunshine，也没有新增后台服务。
- Gamescope 使用独立的无头画面与输入路径，但从桌面 Steam 切入时仍需等待旧客户端退出。已发现息屏会阻塞桌面 Steam 退出，处理见下节。KDE 桌面入口可以显示解锁界面；真实锁屏后的游戏串流仍需单独验证。
- 修改前配置和说明备份：`autolock-backup-20261008-030858/`。

## Steam Deck

主机 Steam 菜单快捷键：在串流中长按 Deck 左上角的 View/Select 键（两个重叠方框）2 秒后松开，Sunshine 会模拟主机手柄的 Home/Guide 键。由 `~/.config/sunshine/sunshine.conf` 的 `back_button_timeout = 2000` 实现；Deck 自身的 Steam 键仍打开 Deck 本机菜单。短按 View/Select 保留原功能；长按可能先触发游戏自己的 View/Select 功能，再打开主机菜单。

此设置同时适用于 Gamescope 与 KDE 桌面串流，配置重载需要重启 Sunshine；有游戏运行时不要重启该 Gamescope 服务。

1. 在桌面模式的 Discover 中安装 Moonlight（Game Streaming）。
2. 打开 Moonlight，手动添加 `<HOST_LAN_IP>`，点击主机发起配对。
3. 在主机访问 https://localhost:47990 ，登录后在 PIN 页面输入 Deck 显示的配对码。
   登录信息保存在 `~/.config/sunshine/admin-login.txt`（仅当前用户可读）。
4. 当前匹配设置：1280×720、90 FPS、HEVC，HDR 关闭，硬件解码保持自动；码率按网络情况选择。主机的渲染和捕获保持 2560×1440。
5. 在 Moonlight 中直接点击游戏封面，在 Gamescope 中运行该游戏；也可打开置顶的 `00 Desktop (KDE)` 控制实际桌面，或 `01 Steam Big Picture` 进入 Steam 大屏。Moonlight 中确认结束游戏/大屏应用会终止游戏，未保存进度会丢失；单纯断开连接则保留游戏，方便继续连接。
6. 如需在 Deck 游戏模式启动，在桌面 Steam 中将 Moonlight 添加为非 Steam 游戏。

直接使用局域网地址，不经 Steam SDR；局域网中断会中断连接，不会回退到 Steam 公网中继。
主机地址来自当前网络配置；如果路由器重新分配了地址，需要更新 Moonlight 的主机 IP。

## 管理

配置：`~/.config/sunshine/sunshine.conf`
应用：`~/.config/sunshine/apps.json`
日志：`journalctl --user -u app-dev.lizardbyte.app.Sunshine -n 100`
重启：`systemctl --user restart app-dev.lizardbyte.app.Sunshine`
停止并禁用自启动：`systemctl --user disable --now app-dev.lizardbyte.app.Sunshine`

管理员凭据是本次生成的随机密码，可在管理网页中修改。

## 全部游戏直接启动（2026-10-09）

Moonlight 提供 24 款已安装游戏的独立入口。点击游戏时，Steam 以普通客户端的 `-silent -applaunch APPID` 在后台启动，继续提供授权、Proton、Steam Input、云存档和现有游戏启动参数。此类串流中的 Steam 和游戏带有 `SUNSHINE_GAMESCOPE_MODE=direct`，不会通过 `-gamepadui` 启动；不影响从本机桌面打开 Steam 的方式。

按用户后续要求，已恢复可选的 Steam 大屏入口，并将两个常用入口命名为 `00 Desktop (KDE)`、`01 Steam Big Picture`。官方 Moonlight Qt 按名称排序，因此使用固定序号前缀实现置顶；同步脚本保留两个入口、各自捕获/启动命令和封面，反复同步不会重复或删除它们。置顶修改前备份：`pinned-entry-backup-20261009-211400/`。

最近游玩排序（2026-10-09）：按用户提出的主机脚本改名方式实现，不修改 Deck 客户端。游戏名添加 `02.01`、`02.02` 等前缀，依据各 Steam 安装清单中的 `LastPlayed` 从新到旧排序；时间相同或从未游玩的游戏再按名称、Steam App ID 排序。`02` 为游戏分组，后面的序号自动补零，超过 100 款游戏也不会挤到两个常用入口前面。Steam 记录包括本地和串流游玩；脚本只读取记录，不修改游玩时间。

刷新时机是 Sunshine 服务启动时，以及在 Moonlight **结束应用**后。每个托管入口的准备命令最前面增加 `true` / `sync-games.py --after-session` 这一对钩子；Sunshine 倒序执行退出命令，因此同步在 Steam 正常退出、写回安装清单之后运行。桌面入口也有相同钩子。启动失败不会凭空制造最近游玩记录。单纯断开串流不会执行退出钩子，也不会改名。当前已打开的旧会话仍使用启动时的退出命令，新增钩子从下一次启动入口开始生效。

Sunshine 用应用名称和封面生成应用 ID，所以不能在正在游玩或可恢复的会话中随意改名。手动执行同步时会检查本机 `/serverinfo`，有活动会话则跳过；退出钩子使用内部参数跳过 HTTP 检查，避免等待 Sunshine 自己正在执行的退出回调。排序变化会改变相应游戏的 Moonlight 应用 ID，客户端可能重载封面，原先单独创建的游戏快捷方式或收藏可能需要重建；两个置顶入口的名称、封面和 ID 保持不变。

已按现有真实游玩记录更新 24 款游戏，无需重启当前大屏会话；客户端重新进入主机应用列表即可获取新名称。验证覆盖最近时间排序、相同时间、同名游戏、自定义入口保留、重复同步不改写、活动会话跳过和 120 款游戏的置顶顺序；当前大屏会话 ID 未改变，24 张游戏 PNG 封面仍有效。没有新增服务、定时器或常驻监测。修改前备份：`recent-sort-backup-20261009-212122/`。

`gamescope/sync-games.py` 读取 Steam 安装清单生成 `apps.json`，排除 Proton、Steam Linux Runtime、原声带、Wallpaper Engine 和 Lossless Scaling；封面从本机 Steam 缓存读取并转成 PNG，保存到 `gamescope/game-covers/`。保留 KDE 桌面及其他非本脚本管理的入口。新安装的游戏在下次服务启动或结束 Moonlight 应用时加入。同步失败则沿用已有列表。

封面修复（2026-10-09）：初版直接引用 JPEG，并漏掉 `APPID/library_600x900.jpg` 和哈希子目录内的 `library_600x900_schinese.jpg`，导致 17 款游戏回退到 Steam 通用图标，其余 7 张 JPEG 无法通过 Sunshine 的 PNG 校验。现递归查找各缓存布局，优先中文封面并真正转换为 PNG；源图片 SHA-256 未变化时复用已有 PNG。24 款游戏均有独立封面，已逐张通过 Sunshine `/api/covers/INDEX` 验证 HTTP 200、`image/png` 及文件内容一致，记录在 `gamescope/game-covers/verification.json`。应用列表请求会重新载入 `apps.json`，无需重启服务；Deck 上退出并重新打开 Moonlight、重新进入主机应用列表即可获取更新。备份在 `covers-backup-20261009-210712/`。

`session-host.py` 的 `start-app APPID` 将指定游戏的焦点优先级设为 `[APPID, 769]`，保留静态待机画面作为游戏启动前、退出后的回退画面。同一游戏已运行时恢复会话，不重复启动；另一游戏仍在运行时拒绝切换。Moonlight 结束应用会通过下面的退出钩子结束串流游戏与后台 Steam；单纯断开串流保留游戏。

### Moonlight 确认退出后结束游戏（2026-10-09）

24 款游戏和 Steam 大屏入口的启动命令不变，退出命令改为 `control.py end-stream`。该命令通知现有 `session-host.py` 先清理串流游戏，再正常退出后台 Steam，并按原逻辑恢复本地 Steam。排序钩子仍最后执行。桌面入口不使用强制退出命令，不会因此终止本地桌面应用。

`stream_games.py` 只检查现有 Sunshine 服务的 cgroup 及子 cgroup、当前用户的进程；以 `SUNSHINE_GAMESCOPE=1` 和 Steam 游戏 ID/SteamLaunch reaper 为游戏根，连同其子进程一起清理。共享 Steam 客户端不作为游戏根。先发送 SIGTERM，等待最多 2 秒，再用 SIGKILL 清理仍存活的游戏进程；通过 pidfd 和进程启动时间避免 PID 重用造成误杀。处理只在退出时运行，没有新增常驻服务、定时器或游戏期间轮询。

普通 `control.py stop`、从桌面切换 Steam、启动另一个游戏仍保留“游戏运行时拒绝切换”的保护；强制处理仅接入 Sunshine 的应用终止钩子。Moonlight 确认结束应用会触发，单纯断开连接不触发；管理员主动停止 Sunshine 等导致应用终止的操作也可能执行退出钩子。确认结束会丢失未保存的游戏进度。

已用独立模拟进程验证：不响应 SIGTERM 的游戏和脱离进程组的子进程会被清理；模拟本地游戏、共享 Steam、其他 cgroup 进程保留；重复执行无残留时安全返回。还检查了普通 stop 的拒绝行为、所有入口钩子、最近排序最后执行及同步幂等。已重启现有服务生效；真实游戏的 Deck 端退出交互待下次使用确认。修改前备份：`moonlight-force-quit-backup-20261009-213848/`。

渲染和捕获仍为 2560×1440 / 90 Hz，Sunshine 按客户端设置编码为 720p / 90 FPS，GameMode 及性能配置继续由原游戏包装脚本管理。

已实际以后台 Steam 启动《咩咩启示录》：Steam 命令行没有 `-gamepadui`，游戏的 `SteamTenfoot` / `SteamDeck` 环境变量均未设置，Gamescope 焦点为 1313140，PipeWire 捕获取得正常游戏标题画面。其余游戏的入口已生成，未逐个启动验证。直接启动不能保证第三方启动器或游戏主动请求的 Steam 叠加界面都不出现，原始文本输入卡住问题仍需在此模式下复测。

备份：`direct-game-backup-20261009-204935/`。手动启动示例：

```sh
sunshine-gamescope start-app 1313140
sunshine-gamescope status
sunshine-gamescope stop
```

以下早期“大屏会话”记录保留用于排障；当前 Moonlight 游戏入口使用上面的直接启动方式。

## 正式 Gamescope 会话（2026-10-07）

继续使用原 Sunshine 用户服务、主配置、证书与配对，不需要重新配对，没有 10 分钟测试超时。
`~/.config/systemd/user/app-dev.lizardbyte.app.Sunshine.service.d/gamescope.conf`
将原服务启动命令改为会话管理器。它管理 Gamescope、静态待机画面、PipeWire 保持连接的消费者、
私有捕获适配器以及 Sunshine。没有新增限帧监测服务，也不再定时修改 MangoHud。
静态待机画面不持续绘制动画。

以下是 2026-10-08 的焦点排障历史；其中的 `--steam` 已于 2026-10-09 按用户要求移除，当前不启用 Steam 集成模式。

2026-10-08 焦点修复：`gamescope/run.py` 增加 `--steam`。普通模式在窗口映射时以 X11 窗口 ID 代替 Steam 应用 ID，无法可靠使用 Steam 提供的游戏焦点优先顺序；Steam 窗口因通知重新显示时可能抢走游戏焦点。Steam 集成模式能识别游戏、Steam 大屏、非交互通知和主动打开的菜单。

`gamescope/session-host.py` 为静态待机窗口设置 `STEAM_GAME=769`，并且只在显示待机画面时初始化 `GAMESCOPECTRL_BASELAYER_APPID=[769]`、`GAMESCOPECTRL_BASELAYER_WINDOW=[0]`；启动 Steam 后由 Steam 接管这些属性，避免启用集成模式后空闲画面无可用焦点。没有增加焦点监测服务或定时抢回焦点的逻辑。

验证：在独立 Gamescope 中用模拟游戏、Steam 窗口、通知和菜单，对比两种模式；普通模式复现 Steam 窗口重新映射后丢失游戏焦点，Steam 模式通过游戏键盘输入、通知不抢焦点、主动菜单输入、关闭菜单返回游戏、退出游戏返回 Steam 的检查。正式会话已确认 `GAMESCOPE_FOCUSED_APP=769`，键盘焦点位于可见 Steam 大屏窗口内部。真实好友通知与真实游戏组合仍需后续实际游玩验证。修改前备份：`steam-focus-backup-20261008-112314/`。

从 Moonlight 打开 Steam Big Picture 时，正常退出空闲的本地 Steam，然后在 Gamescope 中启动大屏。
如果已在 Gamescope 中运行，则恢复该会话。单纯断开 Moonlight 连接保留会话，便于重新连接。
在 Moonlight 选择结束应用时，现通过 `end-stream` 结束仍运行的串流游戏，再正常退出串流 Steam，并在原本运行本地 Steam 时恢复它。
普通切换命令仍会在游戏运行时拒绝结束 Steam；请先在游戏内保存退出，或在 Moonlight 明确确认结束应用。
从桌面 Steam 图标启动，也会将空闲的串流 Steam 切回本地。

### 息屏时从桌面 Steam 切入（2026-10-08）

10:58 的失败发生在 `control.py start` 准备命令：桌面 Steam 已收到退出请求，但 35 秒内未退出，Sunshine 因而拒绝启动应用。随后在未锁屏、仅 DPMS off 的情况下复现；临时唤醒显示输出后，旧 Steam 在 2.6 秒内正常退出。

`session-host.py` 现在仅在需要关闭桌面 Steam、且所有 KDE 输出都已 DPMS off 时，临时恢复显示输出，让客户端完成正常退出；退出完成或失败都会在 `finally` 中恢复 DPMS off。切换时实体屏幕可能亮几秒。已有亮屏输出、Steam 已在 Gamescope 中运行或正在运行游戏时，不触发这项唤醒处理。不调用解锁接口，不修改电源配置，也不强制结束 Steam。

`control.py` 的通信超时调整为 85 秒以覆盖额外的有界显示控制调用；Steam 自身的退出等待仍是 35 秒。会话管理器记录切换结果与 DPMS 恢复状态，便于区分准备命令错误和视频捕获错误。没有新增后台服务或常驻轮询。

验证：正式服务加载后，从 DPMS off 的桌面 Steam 切入 Gamescope 用时 3.79 秒、返回成功，切换后仍为 DPMS off。辅助检查覆盖退出成功与异常时恢复息屏，以及已有亮屏输出和 headless Steam 时不修改 DPMS。实际锁屏后的 Moonlight 端到端启动待客户端重试确认。

修改前备份：`steam-dpms-switch-backup-20261008-114941/`。

手动管理：

```sh
sunshine-gamescope status
sunshine-gamescope start
sunshine-gamescope stop
```

键鼠转发模块 `gamescope/input-route.so` 仅加载到 Sunshine，拦截其虚拟键鼠事件并送到
Gamescope Xwayland；桌面入口则让虚拟键鼠事件正常进入 KDE。不读取实体输入，不修改系统输入设备权限。手柄仍使用原虚拟手柄路径。
模块不传入 Steam 或游戏进程。已在独立窗口验证按键按下/释放和鼠标事件，实体桌面光标未移动。
2026-10-09 已增加触屏点按/绝对鼠标的主机端修复，见下节。原先 Gamescope 缺少
Sunshine 查询逻辑桌面尺寸所用的 XDG_OUTPUT 协议，导致坐标换算时取得零尺寸；
仅测试底层 XTest 绝对鼠标事件不能覆盖这一问题。
已验证真实 Steam 大屏位于 Gamescope 中且 PipeWire 可以捕获其画面。
实际游戏表现和 Steam Deck 手柄需要从正式入口继续验证。
重启 Sunshine 会重启整个独立游戏会话，因此应先保存并退出游戏再重启服务。

实现与日志在 `~/.local/share/sunshine-setup/gamescope/`；主 Sunshine 日志仍为
`~/.config/sunshine/sunshine.log`。输入适配模块的源文件与编译说明也保存在该目录。
升级 Sunshine/libvirtualhid 后应复测输入；服务启动时会检查所依赖的导出函数。

备份在 `~/.local/share/sunshine-setup/gamescope-migration-backup-20261007-225807/`。
如需退回 KDE 捕获：先保存并退出游戏，执行 `sunshine-gamescope stop`，停止 Sunshine；
从备份恢复 `sunshine.conf`、`apps.json`、`steam-gaming` 和 `steam-game-run`，移除上述
`gamescope.conf` 服务覆盖文件，然后 `systemctl --user daemon-reload` 并启动 Sunshine。
旧 MangoHud 限帧监测服务无需恢复。

### Deck 触屏点按坐标修复（2026-10-09）

正式修复仍在 `gamescope/input-route.so` 内，由 `private-session.py` 的 `GAMESCOPE_INPUT_GEOMETRY=1` 启用。新增 `input-geometry.c/.h`：保留 KDE 提供的真实 Wayland 连接及 EGL/dmabuf 图形协议，只包装 Sunshine 自身的输出信息监听回调；在 Gamescope 捕获模式下向它报告单个、原点为 0,0、尺寸与 Gamescope Xwayland 一致的显示器（当前 2560×1440）。桌面捕获模式不改写尺寸，Mesa/EGL 自己的监听回调也不改写。不修改 KDE 实际显示器设置，视频仍来自 Gamescope 的 PipeWire 节点。

绝对鼠标转发同时改为读取虚拟设备声明的轴最小值/最大值，按每个设备分别保存坐标并映射到 Gamescope，避免假定所有设备范围固定为 0…65535。键盘、相对鼠标和手柄原有路径保留。输入库仍只加载到 Sunshine，启动游戏前会清除 LD_PRELOAD。没有新增服务、辅助进程、轮询或后台工作线程。

构建：`sh gamescope/build-input-route.sh`，使用系统已有的 Wayland 协议头文件与库；以临时文件构建后原子替换 `.so`。Gamescope 仍为 pacman 管理的原版 `3.16.31-1`，未重新加入 `--steam`。

验证：`gamescope/touch-tests/` 在一次性 640×360 Gamescope 中复现旧库缺失输出尺寸，再验证新库的完整尺寸、九个位置的点按、0…65535 和 -100…32767 两种轴范围；键盘按下/释放、相对鼠标位移及桌面模式真实尺寸查询均通过。正式 Sunshine 已加载新库并重启，日志确认 XDG_OUTPUT 缺失错误消失，H.264 / HEVC / AV1 NVENC 初始化全部成功，没有致命初始化错误。此修复针对触屏作为绝对鼠标的点按定位，不新增原生多指触控或手写笔协议；Deck 端实际点按效果仍需重新连接后确认。

备份：`touch-input-backup-20261009-215223/`。若需回退，退出串流游戏后恢复其中的 `input-route.so` 和 `private-session.py`，再重启原 Sunshine 服务。调整源码后只替换 `.so` 不会改变正在运行的 Sunshine，必须重启才能加载。

## KDE 桌面入口（2026-10-07 新增）

Moonlight 的同一主机现在提供 `Desktop (KDE)` 和原 `Steam Big Picture` 两个入口。
桌面入口捕获本机 `eDP-2` 的真实 KDE 桌面，不经过 Gamescope 合成；本机桌面与远程画面同步。
桌面源保持 2560×1440，Sunshine 仍按 Moonlight 选择缩小、编码为 720p/90 FPS。
实体显示器保持 165 Hz，桌面模式不应用 Gamescope 的 90 FPS 游戏限制。

通过 KWin 原生 screencast 协议取桌面 PipeWire 节点；与 Sunshine 自带 KWin 后端使用相同协议。
隐藏的 `~/.local/share/applications/org.local.SunshineDesktopCapture.desktop` 为该捕获助手
声明 KWin 接口权限，不会增加桌面图标，也无需每次弹出屏幕选择器。
`gamescope/desktop-capture/` 保存助手源码、KDE 官方协议定义和 `build.sh`，使用系统已有库编译。
助手仅在桌面入口选中期间运行，结束该入口即停止；没有新增 systemd 服务或限帧监测服务。

`gamescope/capture-select.py` 通过用户私有 socket 切换捕获源。
私有适配器验证节点的 ID、serial、所属进程和用户；Gamescope 节点与 KDE 节点分别验证。
输入适配模块通过一个共享内存字节读取当前目标，无每次输入的文件读取或定时轮询；
桌面模式恢复虚拟键鼠的正常系统输入，同时将 Sunshine 的 Wayland 尺寸查询切到 KDE，
游戏模式继续送入 Gamescope Xwayland。切换入口本身无需重启 Sunshine。

已验证：KDE 真实 1440p 帧、720p HEVC NVENC 编码、Sunshine 自身 KDE 捕获初始化，
以及桌面模式只移动 KDE 光标、Gamescope 模式的键盘和鼠标回归测试。
Steam Deck 上的实际桌面交互仍需连接新入口确认。

本次变更备份：`~/.local/share/sunshine-setup/desktop-entry-backup-20261007-235146/`。

## 历史：Gamescope 独立捕获实验（已被正式配置替代）

以下为最初的立方体测试记录；旧测试启动器已经停用，避免误停正式串流会话。原启动命令：

```sh
~/.local/bin/sunshine-gamescope-test
```

Moonlight 刷新同一台主机的应用列表，选择 `Gamescope 90 FPS Test`。
当前内容只有 Vulkan 旋转立方体，不会启动或结束现有 Steam 游戏。
退出测试串流、测试组件退出，或启动约 10 分钟后，自动恢复原 Sunshine。
立即恢复：

```sh
~/.local/bin/sunshine-gamescope-test stop
```

实现：Gamescope headless 1280×720、90Hz → 自己的 PipeWire 视频节点 →
私有 D-Bus ScreenCast 适配器 → Sunshine portal 捕获 → NVIDIA NVENC。
适配器检查节点序号和 Gamescope 进程归属；不会替换 KDE 的屏幕共享服务。
Sunshine 只在测试进程中禁用文件能力提权，以便使用私有 D-Bus；系统二进制不改动。
复制现有配对状态和证书到仅用户可访问的测试目录，因此使用原主机地址及端口。
临时 systemd 用户服务只在测试期间运行，未添加开机自启。

已验证独立视频节点约 90.01 FPS，H.264、HEVC、AV1 的 NVENC 启动探测通过。
第一次 Deck 连接成功但黑屏：Sunshine 将实际协商到的内存缓冲误交给 NVIDIA
DMA-BUF 导入路径，持续报告 `Couldn't import RGB Image: 00003009`。
修正仅测试 Sunshine 进程的 EGL 厂商选择为 Mesa，使其使用 CUDA 内存上传，
Gamescope 和测试程序仍在 NVIDIA 上运行，编码仍为 NVENC。
已用真实视频帧独立完成 NVENC 编码及解码；用户已于 22:50 确认 Deck
可以看到旋转立方体。该次实际串流使用 HEVC NVENC、约 63 Mbps，Sunshine
启用 11.111111 ms 帧间隔（目标 90 FPS），连接后没有 RGB 导入或转换错误。
这确认了独立画面捕获通路；没有据此测定 Deck 实际显示帧率或输入延迟。
真实游戏帧时间和手柄输入尚未验证。
当前 Gamescope/NVIDIA 组合在捕获频繁开关时曾崩溃，额外保持一个 PipeWire
消费者后启动探测稳定；目前使用内存缓冲，有额外拷贝开销，不能据此认定比原方案更快。
headless 的键鼠路由尚未实现，远程键鼠仍可能作用于本地 KDE，因此此入口仅用于视频验证。
启动真实 Steam 游戏还需要处理已有 Steam 实例、输入和现有 MangoHud 限帧配置。

脚本与测试日志：`~/.local/share/sunshine-setup/gamescope-test/`。
主配置 `~/.config/sunshine/` 和 Steam 游戏启动参数未因本次实验修改。


## 2026-10-09：10-bit 排查，保持 NVENC

当前 PipeWire 内存缓冲 → CUDA 转换只支持 NV12/YUV444P，10-bit 探测会失败。日志出现 Creating encoder / Color depth: 10-bit 仅代表开始尝试，不能视为成功。NVENC 当前通告不含 HEVC Main10 / AV1 Main10，客户端 HDR 提示属实。

AMD VA-API 在独立启动探测中通过 Main10（通告 0x30301），但真实 Gamescope 视频帧导入失败（Couldn't import RGB Image: 0000300C），导致黑屏。已恢复原 sunshine.conf 和 NVENC，未强制通告 HDR。备份及失败配置保留在 10bit-vaapi-backup-20261009-233218/。下一步必须先验证真实帧的格式转换，不能仅凭能力探测替换正式编码器。码率仍由 Moonlight 请求。


## 2026-10-10：10-bit SDR 内存帧转换修复（当前生效）

旧 NVENC 的 CUDA 内存转换只支持 8-bit；简单改为 VA-API 又会把 PipeWire 实际协商到的 SHM 帧误交给 DMA-BUF 导入器，造成 `Couldn't import RGB Image: 0000300C` 黑屏。

当前配置使用 `encoder = vaapi`，`gamescope/private-session.py` 每次启动将 AMD PCI 0000:66:00.0 的稳定路径解析成当前 render 节点并传给 Sunshine。NVIDIA 继续渲染 Gamescope/游戏。

新增 `gamescope/capture-shm.c` / `.so` 与 `build-capture-shm.sh`：只在 sunshine 进程且 `SUNSHINE_PIPEWIRE_FORCE_SHM=1` 时启用。适配 Sunshine 动态加载 EGL 接口的方式，使 DMA-BUF 格式查询返回零种格式，从而选择已有的 RAM 上传转换器；实际 EGL 上下文、上传与编码仍使用 Sunshine 原实现。与既有 input-route.so 一同预加载，既有输入库会移除子应用的 LD_PRELOAD。没有新增常驻服务、帧率监测或码率覆盖。

这是一项局部兼容修复：其 dlsym/EGL 接口适配需要在 Sunshine、GL 加载器或驱动大幅升级后重新验证。源码通过 `sh gamescope/build-capture-shm.sh` 重建。

验证使用临时目录解包的仓库 Moonlight 6.2.0（未安装软件包）、只监听 127.0.0.1:48989 的独立 Sunshine、私有 D-Bus/Portal、独立 NVIDIA Gamescope 动态立方体及独立接收窗口。输入和录音在测试服务器禁用。正式服务与正式配对未被测试修改。

* Main10：源 2560×1440/90，客户端 1280×720/90，实际格式 0x200；软件解码像素 yuv420p10le、Rec.709、全范围。2700 帧统计约 90.37 FPS；已检查真实解码 PNG 为正常立方体，未见 RGB 导入/转换错误。
* Main8：实际格式 0x100、yuvj420p；已解码 900 帧，没有转换错误。此次本机软件接收统计约 51.31 FPS，不把它作为 Deck 硬件解码性能保证。
* 客户端测试码率从 50000 改到 18000 Kbps 后，服务端实际视频码率随之变化，分别约 38.988 / 13.388 Mbps；协议开销预算与客户端实现会影响视频码率，主机未写死码率。
* 正式服务已加载适配器，通告 0x30301，HEVC Main10 和 AV1 Main10 位均为真。AV1 仅验证初始化能力；推荐 Deck 先用已验证的 HEVC。

Moonlight 中 HDR 开关启用 10-bit 协商；Gamescope 和游戏保持 SDR，目标是 10-bit SDR，不能当作原生 HDR 捕获。天空色带实际改善程度和 Deck 延迟需用户重连比较。

诊断证据：`color-tests/verified-main10/`、`color-tests/verified-main8/`。回滚需同时恢复备份中的 sunshine.conf 与 private-session.py，再在游戏退出/串流结束后重启原 Sunshine 服务；仅改回 encoder 不足以完整回滚。

本次完整备份：`10bit-shm-backup-20261010-000229/`。此前各节的 NVENC、失败 VA-API 切换和回滚记录为历史过程。

正式 Deck 会话验证：2026-10-10 00:04:17 与 00:05:03 两次连接均实际使用 hevc_vaapi、10-bit SDR Rec.709、JPEG/full 范围，视频码率约 50.188 Mbps，未再出现 RGB 导入或图像转换错误。视觉色带改善仍待用户比较。


### 2026-10-10 色带排查后续

用户确认：10-bit 生效后仍有色带，Steam 大屏背景也能看到；Deck 客户端为 Moonlight 6.1.0。目前不能将色带确定归因于码率、源图或客户端。

已保存编码前的 Steam 窗口图 `color-tests/xsource-35651657.png`（2560×1440、8-bit RGB）。同图的隔离串流对比因临时配对失败未完成；此次没有有效的新解码对照，不能用旧的测试帧作为对照。临时进程已清理，正式服务未重启、配置未更改。

下一步：Deck 通过 Discover 更新 Moonlight 至 Flathub 已提供的 6.2.0，保留 HEVC、HDR 协商 10-bit SDR、720p/90 和当前码率，对同一大屏渐变比较。6.2.0 官方发布说明包含颜色转换和色度采样位置修复，但不能保证更新消除本机色带。
参考：https://github.com/moonlight-stream/moonlight-qt/releases/tag/v6.2.0


### 2026-10-10 主机端 SDR → HDR10（已应用）

按用户要求，转换发生在主机 Sunshine 的 GPU 颜色转换阶段，Deck 客户端保持官方颜色处理。Gamescope 仍输出 SDR BGRx；主机将 sRGB 解码到线性亮度、从 BT.709 转 BT.2020，并按 SDR 白色 203 nits 编码为 PQ，再编码 HEVC Main10。开启 HDR 的客户端收到 BT.2020/PQ HDR10；普通 SDR 客户端仍收到 Rec.709 SDR。没有额外拉伸高光，这不等于游戏原生 HDR，也不能恢复 SDR 源图已经丢失的精度。

文件：`gamescope/capture-hdr.c`、`capture-hdr.so`、`build-capture-hdr.sh`、`capture-hdr.sunshine.sha256`；`private-session.py` 为 Sunshine 设置 `SUNSHINE_SDR_TO_HDR=1` 并加载 helper。保留原 `capture-shm.so` 作为回退路径。没有新增 systemd 服务。

为与 Sunshine 的 HDR 协商兼容，helper 在 Sunshine 进程内为待转换的 SDR 捕获帧设置内部 HDR 协商信息，并同步注入真正的 GPU 色彩转换。只有 BT.2020 编码矩阵执行转换，Rec.709/601 路径不转换。原生 PQ 输入不受此实验性 SDR 转换 helper 支持。它不是原生 HDR 捕获支持。

版本保护：启动时校验 `/usr/bin/sunshine` SHA-256。Sunshine 软件包更新后若哈希不同，自动使用稳定 SDR 路径并记录提示；需重新验证 HDR/SDR 实际视频后再更新哈希文件，不要盲目放行。

验证：独立实例实际解码得到 yuv420p10le、BT.2020，按 PQ 反算回原始 SDR，平均 RGB 误差约 0.52/255；关闭 HDR 的回退帧为 yuvj420p/Rec.709，误差约 0.61/255。Deck Moonlight 6.2.0 的实际会话使用 VAAPI 解码 + Vulkan/libplacebo，收到并输出 10-bit PQ（transfer=12）；约第 900 至 1800 帧的稳定区间为 89.3 FPS。首次启动预热明显，未据此保证所有游戏帧率。肉眼色带改善待用户确认。

客户端的抖动/SDR→HDR helper 只做过临时测试，没有持久化 Flatpak override。正式输出 HDR 的是主机。当前 Deck 自选参数为 1280×800、90 FPS、64 Mbps；主机仍按客户端请求协商，未锁死码率。

回退备份：~/.local/share/sunshine-setup/sdr-to-hdr-backup-20261010-005141
回退时先退出游戏，再将备份中的 `private-session.py` 恢复到 `gamescope/private-session.py`，然后重启现有 `app-dev.lizardbyte.app.Sunshine.service`。无需卸载系统软件包。


## 2026-10-12 NVENC 同显卡捕获试用

当前配置改为 NVIDIA NVENC；private-session.py 指定 NVIDIA EGL 和 PCI 0000:01:00.0 的 render 节点，仅保留 input-route.so，移除 capture-shm/capture-hdr 预加载。run.py 的 GStreamer 保活改用 DMA_DRM/XR24 DMA-BUF caps。普通 BGRx + DMABuf caps 会触发 gst_caps_is_fixed 失败，最终 DMA_DRM 配置已消除该错误。Sunshine 日志已确认 using DMA-BUF buffers，H.264/HEVC/AV1 NVENC 探测成功，并在刷新等待画面时实际收取 5 帧 DMA-BUF 成功。没有新增后台服务。仍保持原版 Gamescope 1440p/90；客户端控制串流分辨率、帧率、码率。原版 PipeWire 源仍为 SDR BGRx；本次没有增加 HDR。尚待 Moonlight 实际图像及游戏性能对比，不能据此宣称所有内部处理均零复制。

修改前 3 个文件备份：`~/.local/share/sunshine-setup/nvenc-test-backup-20261012-180344`；当前验证记录 `nvenc-active.json`。回退需恢复该目录中的 private-session.py、run.py、sunshine.conf 至各自原路径，再于无游戏运行时重启现有 Sunshine 用户服务。


### 2026-10-12 DMA-BUF 黑屏修复试用

用户实测此前 NVENC 90 FPS 黑屏。独立读取同一 Gamescope DMA-BUF 确认：NVIDIA 的 XR24/linear modifier 标为 external-only，直接 GL_TEXTURE_2D 导入返回 GL_INVALID_OPERATION 0x502，而 GL_TEXTURE_EXTERNAL_OES 成功。新增 gamescope/capture-dmabuf.c/.so，启用开关 SUNSHINE_NVIDIA_EXTERNAL_DMABUF=1；仅在 Sunshine 对 linear XR24 DMA-BUF 导入时，用 external sampler 在 GPU 上绘制到 RGBA8 普通纹理，随后继续 Sunshine 的 GL/CUDA/NVENC 转换。保留 GL 状态、按上下文管理资源；无 CPU 图像回读或上传，增加一次 GPU 图像转换，并非严格零复制。构建命令为 gamescope/build-capture-dmabuf.sh。

独立探针修复前 GL=0x502；修复后 GL=0、FBO 完整、实际像素范围 24..255，已排除全黑。诊断源码和日志保存在 nvenc-dmabuf-debug/。已加载补丁并重启，等待 Moonlight 最终画面确认；不能把仅收到 DMA-BUF 或初始化编码器当成最终画面验证。

后续验证：用户已确认 Moonlight 画面恢复；正式连接确认 DMA-BUF + HEVC NVENC，当前连接未再记录 OpenGL 错误。保留该修复作为当前配置。游戏帧时间或编码延迟改善尚未做 A/B 基准。


## 2026-10-12：恢复 AMD VA-API 编码

用户反馈 NVENC + DMA-BUF 外部纹理转换的游戏帧数低于此前 AMD 方案，已从 nvenc-test-backup-20261012-180344 恢复 gamescope/private-session.py、gamescope/run.py 和 ~/.config/sunshine/sunshine.conf，并重启原有服务。当前 NVIDIA 继续渲染，AMD Radeon 780M 负责 VA-API 编码，PipeWire 使用共享内存捕获；加载 input-route.so 与 capture-shm.so，不再加载 capture-dmabuf.so。NVENC 代码和切换前配置保留备查。未新增后台服务。

保留 2560×1440 / 90 Hz Gamescope 和 90 fps 上限；客户端继续决定串流分辨率与码率。启动探测通过 H264/HEVC/AV1，服务自动重启次数为 0。实际会话帧率尚需重新连接比较。

进一步排查：GTA Enhanced settings.xml 当前保存 RefreshRate=60、VSync=1，可能与 90 fps 目标不一致，尚未修改或确认实际生效；可在游戏内先关闭垂直同步、让 Gamescope 负责限帧。当前 VAAPI 自动模式已为 Mesa 驱动启用 VBR + single-frame VBV，不重复添加码率控制参数。vaapi_quality=speed 会以画质换编码速度，缺少编码瓶颈证据且用户重视画质，暂不修改。


## 2026-12-13：修复 Gamescope 远程启动游戏闪退与 SteamRT3 切换竞态，关闭 HDR 与颜色转换

排查 2026-12-12 晚间串流日志发现两个根因：

1. **Gamescope 3.17.0 WSI 层导致 vkd3d-proton（DX12）游戏闪退**：`gamescope` 升级至 `3.17.0` 后，其隐式 Vulkan WSI 层（`libVkLayer_FROG_gamescope_wsi_x86_64.so`）在 NVIDIA 驱动下强制启用 `VK_EXT_swapchain_maintenance1` 并拦截表面创建，导致 GTA Vice City DE（`1546990` / `vkd3d-proton`）在建立表面后立即异常退出（`Exit code 0x3`、`wl_surface#8 still attached`），即使关闭 HDR 仍会复现。现于 `gamescope/session-host.py` 启动串流 Steam 时设置 `DISABLE_GAMESCOPE_WSI=1` 并移除 `ENABLE_GAMESCOPE_WSI`，绕过该 WSI 层，由 Xwayland 正常渲染至 Gamescope。
2. **SteamRT3 容器化切换竞态**：Steam 更新为 SteamRT3 容器后，存在外层启动器与容器内主进程两个 `steam` 进程；且 `end-stream` 通过 `systemd-run` 异步拉起桌面 Steam 后若立即再次启动串流，新旧 Steam 会同时争抢单实例锁导致串流 Steam 直接退出（`Steam is already running`）。`gamescope/session-host.py` 现记录并等待 `app-steam-local-*.service` 与 Steam 启动器/容器完全退出，在退出期间按需重试 `-shutdown`，并在启动时等待 `~/.steam/steam.pid` 对应的容器内主进程实际在 Gamescope 中就绪。
3. **关闭主机端 HDR 与颜色转换**：按用户要求移除 `gamescope/run.py` 中的 `--hdr-enabled`、`--hdr-debug-force-output`、`--hdr-sdr-content-nits 203`、`DXVK_HDR`、`ENABLE_GAMESCOPE_WSI`，并移除 `gamescope/private-session.py` 中的 `capture-hdr.so` / `SUNSHINE_SDR_TO_HDR` 转换逻辑；仅保留 AMD VA-API 共享内存捕获所需的 `capture-shm.so` 与 `input-route.so`。Steam Deck 端 Deband 滤镜按要求保持未改。

验证：
- 重启 `app-dev.lizardbyte.app.Sunshine.service` 后（`NRestarts=0`），通过 `sunshine-gamescope start-app 1546990` 实测 GTA Vice City DE 稳定进入游戏并持续运行，直接从 Gamescope PipeWire 节点截帧确认输出 2560×1440 正常游戏画面。
- 连续执行两轮 `start` → `end-stream` 快速切换测试均成功，最后桌面 Steam 正常恢复。

修改前备份：`~/.local/share/sunshine-setup/fix-backup-20261213/`。


## 2026-12-14：按 Moonlight 客户端请求动态匹配 Gamescope 刷新率与游戏帧率

为解决 Xbox 客户端请求 60 FPS 时 Gamescope 仍固定以 `-r 90 --framerate-limit 90` 运行、导致游戏按 90 FPS 渲染再被抽帧成 60 FPS 的问题，现已实现按客户端请求帧率（24–240 FPS）动态同步：

1. **启动前同步 Gamescope 刷新率（`SUNSHINE_CLIENT_FPS` + `supervisor.sock`）**：
   - `gamescope/stream_fps.py` 提供帧率归一化（将 29/59/119/143 等 NTSC 截断值规整为 30/60/120/144）及 MangoHud 配置文件生成。
   - `gamescope/control.py` 在收到 `start` / `start-app` 时读取 `SUNSHINE_CLIENT_FPS`（或 `--fps`），先通过 `run.py` 暴露的 `supervisor.sock` 调用 `ensure-fps`。
   - 若当前无游戏运行且目标帧率与运行中的 Gamescope 不同，`run.py` 会通过 `session-host.py` 的 `prepare-respawn` 安全关闭串流 Steam、重建对应 `-r <FPS> --framerate-limit <FPS>` 的 headless Gamescope，并通过 `portal-adapter.py` 的 `update-gamescope` 更新 PipeWire 捕获源。
   - 也可手动切换：`sunshine-gamescope set-fps 60` / `sunshine-gamescope set-fps 90`。
2. **游戏内双保险与中途重连热切换（`mangohud-stream.conf`）**：
   - `~/.local/bin/steam-game-run` 在 `SUNSHINE_GAMESCOPE=1` 下取消 `MANGOHUD_CONFIG` 并设置 `MANGOHUD_CONFIGFILE=~/.local/share/sunshine-setup/gamescope/mangohud-stream.conf`（开启 `no_display` 与 `fps_limit=<FPS>`，不修改本地桌面 `~/.config/MangoHud/MangoHud.conf`）。
   - `gamescope/private-session.py` 监听 Sunshine 标准输出中的 `CLIENT CONNECTED`、`CLIENT DISCONNECTED` 与 `Sunshine frame pacing` / `Sunshine pacing required` 行，当客户端中途断线并以不同帧率重连（不重跑 `prep-cmd`、不重启正在运行的游戏）时，原子更新 `mangohud-stream.conf`，由游戏内的 MangoHud 热重载新帧率上限。
3. **输入路由无感重连（`input-route.c` / `input-route.so`）**：
   - `portal-adapter.py` 将 `/run/user/1000/sunshine-gamescope/capture-mode` 扩展为 64 字节共享内存，写入代际编号 `generation` 与当前 `DISPLAY`；`input-route.c` 在每次转发虚拟键鼠事件前检测代际/`DISPLAY` 变更与 X11 socket 断连，并通过 `XSetIOErrorExitHandler` 安全重连新 Gamescope 的 Xwayland。

修改前备份：`~/.local/share/sunshine-setup/dynamic-fps-backup-20261214/`。


## 2026-12-15：修复 Gamescope 窗口化启动器/Steam 大屏触控偏移、手柄鼠标模式无光标及切帧率重连崩溃

排查 Xbox 60 FPS 实测与鼠标/触控失灵问题，定位并修复三个根因（仍保持 pacman 原版 `gamescope 3.17.0-1` 与 `sunshine 2026.1127.15710-1`，无新增后台服务或轮询）：

1. **彻底移除 `libX11`，改用 `libxcb` 消除 Gamescope 切帧率重建时的 `_XIOError` 崩溃**：
   - 当 Gamescope 因切换目标帧率（如 90 Hz → 60 Hz）重建 `:2` 后，Sunshine 首次发送鼠标事件时，`libX11` 在 `XCloseDisplay` 旧失效连接阶段会直接触发 `_XDefaultIOError` 调用 `exit(1)` 导致 Sunshine 崩溃重启。
   - `gamescope/input-route.c` 与 `gamescope/build-input-route.sh` 现已完全替换为 `libxcb` + `libxcb-xtest` + `libxcb-xfixes`（`ldd input-route.so` 已不再依赖 `libX11.so`），在检测到 `xcb_connection_has_error` 或 `capture-mode` 代际变更时安全断开重连并自动重放当前输入批次。
2. **焦点窗口等比缩放逆映射、同批次先移动后点击及原生虚拟触屏拦截（`input-route.c`）**：
   - Gamescope `wlserver_mousewarp` 期望接收**当前焦点窗口本地坐标** `[0..win_w-1, 0..win_h-1]` 而非 `2560×1440` 输出坐标。此前直接传入 `2560×1440` 导致：Steam 大屏（`1280×800` 等比放大 1.8 倍并带 128 px 左右黑边）出现明显偏移；Rockstar Games Launcher（`1226×600` 云存档冲突弹窗，按钮位于屏幕 `X ≥ 1221, Y ≥ 647`）全部被钳制到窗口右下角 `(1225, 599)` 空白处而完全无响应。
   - `input-route.c` 现通过 XCB 事件驱动跟踪 `GAMESCOPE_FOCUSED_WINDOW` / `STEAM_OVERLAY` / 输入焦点窗口几何尺寸，将 `2560×1440` 输出坐标精确逆映射回焦点窗口本地坐标；在单次 `write()` 同一批次内确保 `ABS_X`/`ABS_Y` 先于 `BTN_LEFT`/`BTN_TOUCH` 刷新指针位置；同时拦截 `libvirtualhid Touchscreen`（`ABS_MT_*` / `BTN_TOUCH`）与 `libvirtualhid Pen Tablet`，防止在 Gamescope 模式下漏入本地 KDE 桌面。
3. **无头 Gamescope 光标合成叠加（`input-route.c` + `capture-shm.c`）**：
   - 无头 Gamescope 的 `paint_pipewire()` 不会绘制硬件/X11 光标，且未输出 `SPA_META_Cursor`，导致 Xbox 手柄鼠标模式移动时画面看不到光标。
   - `input-route.so` 导出 `gamescope_cursor_overlay`，按 XFixes 通知缓存当前 ARGB 光标并在鼠标/触控活动后 5 秒内（且仅当应用未隐藏光标、非 KDE 桌面模式时）计算等比缩放后的光标叠加块；`capture-shm.so` 挂钩 `glTexSubImage2D`，在 Sunshine 上传 `2560×1440` `GL_BGRA` 帧后紧接上传光标局部子块，无需修改只读 PipeWire `MemFd` 缓冲。

验证：
- Xbox 实测运行《咩咩启示录》（`1313140`）期间，Gamescope 自动切换为 `60 Hz`、`mangohud-stream.conf` 为 `fps_limit=60`、Sunshine 帧步进 `16.683 ms`，`:2` XPresent 连续 4.0 秒实测渲染 **59.95 FPS**（239 帧，RTX 4060 占用 45% / 49 W）。
- 隔离无头 Gamescope 自动化验证覆盖：既有 9 点触控/键鼠/KDE 桌面尺寸回归测试全部通过；模拟 Rockstar 启动器 `1226×600` 云存档冲突按钮与复选框、Steam 大屏 `1280×800` 边界点按、多指虚拟触屏点按均达到 `±0 px` 零误差；手柄相对鼠标触发 `glTexSubImage2D` 光标子块叠加（KDE 桌面模式自动禁用）；模拟 Gamescope 重建后重连零崩溃。

修改前备份：`~/.local/share/sunshine-setup/input-fix-backup-20261214/`。注意：替换 `.so` 后需在无游戏运行时重启 `app-dev.lizardbyte.app.Sunshine.service` 方可加载到运行中的 Sunshine 进程。


### 2026-12-15 串流 Steam 叠加层不可见与 Steam 截图失效修复

排查 Xbox 串流《GTA：罪恶都市 最终版》（`1546990`）期间看不到 Steam Overlay（包括 Steam FPS 监控与通知弹窗）且 Steam 截图无文件生成的根因如下：

1. **非 `--steam` 模式下继承 `GAMESCOPE_WAYLAND_DISPLAY` 导致 Steam 禁用进程内叠加层并劫持快捷键/截图**：
   - `gamescope/run.py` 为保持原版 `gamescope`（当前运行 `3.17.1`）与直接启动（`-silent -applaunch APPID`）而不启用 `--steam`，但 `gamescope` 仍会向子进程 `session-host.py` 导出 `GAMESCOPE_WAYLAND_DISPLAY=gamescope-0`、`GAMESCOPE_LIMITER_FILE`、`STEAM_GAME_DISPLAY_0` 及 `XDG_CURRENT_DESKTOP=gamescope`。
   - 原 `session-host.py` 直接复制 `os.environ` 传给 `steam-gaming`，使 `libtier0_s.so` 的 `Plat_IsGamescope()` 返回 `1`，`gameoverlayrenderer.so` 上报 Gamescope 类型，从而导致：
     * `steamclient.so`（`CSteamEngine::CheckForOverlayInstancesNeeded`）跳过拉起进程内叠加层 `gameoverlayui`，改为依赖无 `--steam` 下并不存在的外部 Gamescope 合成叠加层；`steamwebhelper` 的通知弹窗回退为独立 desktop X11 窗口（`notificationtoasts_*_desktop`），不会被 Gamescope `paint_pipewire()` 合成进游戏视频流。
     * `steamui.so` 初始化 `CGamescopeControllerLinux`，在 Gamescope 中注册 `Shift+Tab`（`GuideKeyboardHotkey`）等全局热键并改走依赖 `GAMESCOPE_FOCUSED_APP` 的合成器截图路径；在 `steamMode == false` 时，快捷键被合成器拦截，截图也无法落盘。
2. **修复方式（`gamescope/session-host.py`）**：
   - 新增 `steam_client_env(mode, direct=False)`，在所有 `start_steam()` 启动与快速唤起路径中，对传递给 Steam 的环境副本移除 `GAMESCOPE_WAYLAND_DISPLAY`、`GAMESCOPE_LIMITER_FILE`、`WAYLAND_DISPLAY`、`STEAM_GAMESCOPE_*`、`STEAM_GAME_DISPLAY_*`（保留 `session-host.py` 自身的 `os.environ` 不变），并将 `XDG_CURRENT_DESKTOP` 还原为桌面原值（如 `KDE`），同时保持 `DISABLE_GAMESCOPE_WSI=1` 及直连模式清理 `SteamTenfoot`/`SteamDeck`/`STEAM_GAMEPADUI`。
   - 如此 `Plat_IsGamescope()` 返回 `0`，Steam 恢复在游戏进程内通过离屏 `gameoverlayui` 与 `steamoverlayvulkanlayer.so` / `gameoverlayrenderer.so` 直接向游戏 Vulkan/GL 交换链绘制叠加层、FPS 计数、通知与执行截图（不额外创建 X11 窗口，也不影响焦点或触控映射）。
3. **Xbox 串流手柄按键说明**：
   - Xbox 主机系统自身会拦截手柄上的物理西瓜键（Guide）与物理分享键（Share）。使用串流时，可通过 `~/.config/sunshine/sunshine.conf` 中的 `back_button_timeout = 2000` **长按手柄 `View/Select`（双框键）2 秒后松开**触发主机 Guide 键打开 Steam Overlay 并在菜单内截图，或通过键盘 `F12` / Steam Input 自定义绑定触发 Steam 截图（同步保存至 Steam 截图库与 `InGameOverlayScreenshotSaveUncompressedPath` 所设 `<SCREENSHOT_DIR>`）。

验证：
- `python3 -m py_compile` 语法检查通过；`steam_client_env`（`direct` 与 `bigpicture`）环境变量清理及保留 `os.environ` 隔离测试通过。
- 通过 `ctypes` 调用本机 `~/.local/share/Steam/steamrt64/libtier0_s.so` 的 `Plat_IsGamescope()` 实测：原始 Gamescope 环境返回 `1`，经 `steam_client_env` 清理后两种模式均返回 `0`。
- 游戏退出后已重启 `app-dev.lizardbyte.app.Sunshine.service`（`ActiveState=active`、`NRestarts=0`），新 `session-host.py` 已在线生效。

修改前备份：`~/.local/share/sunshine-setup/overlay-fix-backup-20261215/`。


### 2026-12-15 AMD Radeon 780M 核显 NIS v1.0.3 自动 2K → 4K 超分（针对 Xbox）

按用户要求实现“**NVIDIA RTX 4060 专注原生 2K（`2560×1440`）游戏渲染，AMD Radeon 780M 核显负责 2K → 4K NIS 超分 + 4K60 HEVC 硬件编码**”，未修改 `/usr/bin/sunshine`、`/usr/bin/gamescope` 或系统着色器文件，也未新增后台服务：

1. **实现机制（`gamescope/nis-upscale.h`、`gamescope/capture-shm.c`、`gamescope/private-session.py`）**：
   - `nis-upscale.h` 从 MIT 许可的 NVIDIA Image Scaling SDK v1.0.3（`NIS_Config.h` / `NIS_Scaler.h`）移植完整 64 相位 × 6 抽头方向自适应空间超分 + LTI 抗振铃 USM 锐化表至 GLSL ES 3.00（`#version 300 es`）。
   - `capture-shm.c` 在 Sunshine 进程（已由 `private-session.py` 绑定至 AMD Radeon 780M `pci-0000:66:00.0-render` / Mesa RadeonSI）内拦截 `glShaderSource`，将 `sunshine_nis_sample` 注入 `ConvertY.frag` 与 `Scene.frag`，并将 `Scene.vert` / `ConvertUV.vert` / `ConvertUV.frag` 精度由 `mediump`/`lowp` 提升至 `highp` 以消除 4K UV 坐标量化。
   - **自动按需启用（零影响 Steam Deck）**：着色器实时比较输出视口与源纹理尺寸（`abs(dFdx(uv.x)) * srcSize.x < 0.99 && srcSize >= 640×360`）：
     * **Xbox 请求 4K（`3840×2160` > `2560×1440`）**：自动在 AMD 780M 核显上执行单通道 2K → 4K NIS v1.0.3 亮度定向超分 + 锐化，零拷贝直接输出到 4K VA-API 表面；NVIDIA 端与 PipeWire 共享内存仍仅传输 2K 帧（节省 55% 内存拷贝带宽）。
     * **Steam Deck（`1280×800` / `1280×720`）或 `≤ 2K` 客户端**：均匀分支直接跳过 NIS，走原生单次采样，零额外开销。
   - **可调参数**（`private-session.py` 默认开启）：`SUNSHINE_UPSCALER=nis`（设为 `off` / `bilinear` 可关闭对照）、`SUNSHINE_UPSCALER_SHARPNESS=0.30`（`0.00–1.00`，默认 30% 锐度）。
2. **实机硬件验证与基准（AMD Radeon 780M `radeonsi, phoenix, ACO`）**：
   - 独立 GBM + EGL + GLES3 测试验证全部 5 组 Sunshine OpenGL 着色器编译链接零错误。
   - `2560×1440 → 3840×2160` 45° 斜边实测：NIS 峰值边缘梯度 `149` vs 双线性 `109`（**1.37×**），Top-2000 边缘梯度均值 `97.8` vs `72.6`（**1.35×**），UI 细网格对比度标准差 `90.64` vs `74.96`（**1.21×**），平滑渐变区最大偏差仅 `1/255`。
   - `2560×1440` 与 `1280×720` 回归验证：`max_abs_diff` 分别为 `0` 与 `1`（确认不触发超分）。
   - AMD Radeon 780M 实测 200 帧连续耗时（`ConvertY 3840×2160 + ConvertUV 1920×1080`）：**`2.111 ms/帧`**（约 `473.7 FPS` 理论上限，仅占 60 FPS `16.67 ms` 预算的 12.7%；双线性基线 `0.475 ms/帧`）。
   - 已重启 `app-dev.lizardbyte.app.Sunshine.service`（`ActiveState=active`、`NRestarts=0`），`journalctl` 确认 `ConvertY.frag` 与 `Scene.frag` 均加载 `NIS v1.0.3 (sharpness=0.30)`，且 `h264_vaapi` / `hevc_vaapi` / `av1_vaapi` 探测全部通过。
3. **Xbox Moonlight 推荐设置**：将分辨率设为 **`4K (3840×2160)`**、帧率 **`60 FPS`**、编码 **`HEVC`**、码率 **`60–100 Mbps`** 即可自动触发 AMD 核显 2K → 4K NIS 超分输出。

修改前备份：`~/.local/share/sunshine-setup/nis-upscale-backup-20261215/`。


### 2026-12-16 修复 Xbox 4K60 高码率串流偶发画面定格（音频正常）

排查 2026-12-16 凌晨 Xbox 串流《女神异闻录 5 皇家版》（`1687950`）期间偶发画面完全卡住但音频持续正常播放、重连即恢复的根因如下：

1. **VA-API 默认 1 秒 VBV 缓冲导致超大帧跳过 FEC 保护**：
   - `~/.config/sunshine/sunshine.conf` 原未启用 `vaapi_strict_rc_buffer`，Mesa VA-API 使用标准 VBV 缓冲，在 `150–200 Mbps`（纯视频 `119–159 Mbps`）与高反差切屏瞬间偶发输出需 `5–12` 个 FEC 块的超大单帧。
   - Sunshine FEC 上限为 4 块，超过后触发 `Warning: Skipping FEC for abnormally large encoded frame`，以无纠错冗余突发发出上千 UDP 包；Xbox UWP Moonlight 收到残缺或冲爆解码缓冲的无 FEC HEVC 帧时，视频硬件解码线程死锁在最后一帧，而独立 Opus 音频流与主机端游戏渲染仍正常运行。
2. **修复措施**：
   - 在 `~/.config/sunshine/sunshine.conf` 中新增 `vaapi_strict_rc_buffer = enabled`，强制单帧 VBV 缓冲（`bitrate / fps`）限制单帧体积、消除跳过 FEC 的超大帧。
   - Xbox Moonlight 客户端 4K60 HEVC 码率建议设在 **`80–100 Mbps`**（如需纯视频流接近 100 Mbps 可设 `100–120 Mbps`，避免 `150–200 Mbps` 冲爆 Xbox UWP 解码缓冲）。

验证：
- 修改前备份：`~/.local/share/sunshine-setup/vaapi-vbv-backup-20261216/sunshine.conf`。
- 在无游戏运行时（`game_running: false`）重启 `app-dev.lizardbyte.app.Sunshine.service`（`ActiveState=active`、`SubState=running`、`NRestarts=0`），`journalctl` 确认 `config: 'vaapi_strict_rc_buffer' = enabled`，`h264_vaapi` 与 `hevc_vaapi` 均显示 `[VAAPI] Using CBR rate control with single frame VBV size`，NIS 超分（`ConvertY.frag` / `Scene.frag`）及全部 VA-API 编码器探测正常。


### 2026-12-16 为串流 Xbox 手柄新增 `View + RB → F12` Steam 截图快捷键

为解决 Xbox/Moonlight 串流期间无法直接按主机键盘 `F12`、且 Xbox 系统会拦截手柄物理 `Share` 键的问题，在 `gamescope/input-route.c`（`input-route.so`）中新增面向 `libvirtualhid` 虚拟 Xbox `UHID` 手柄（`vendor 0x045e`，基于 `<linux/uhid.h>` 与 `libvirtualhid` / `hid-microsoft` 报告布局）的截图组合键状态机：

1. **快捷键与防误触机制（`View + RB → F12`）**：
   - 同时按下 **`View（双框键）+ RB（右肩键）`**（或先按 `View` 并在 `300 ms` 内按下 `RB`，或 `RB` 先于 `View` `≤ 70 ms` 按下）：通过 `xcb_test_fake_input` 向当前 Gamescope Xwayland 注入 `KEY_F12`（X11 keycode `96`）按下与松开，触发游戏内 Steam 截图；同时对该次按压全程屏蔽送入游戏的 `View`（`data[15] bit 2`）与 `RB`（`data[14] bit 7`）信号直至各自完全松开，避免误打开地图或误触奔跑/攻击。
   - **常规按键兼容性**：
     * 单纯短按 `View`（`< 300 ms` 未配合 `RB`）：松开瞬间立即合成按下并由 `CLOCK_MONOTONIC` 定时器在 `45 ms` 后释放，保证游戏稳定识别短按菜单/地图。
     * 长按 `View`（`≥ 300 ms`）：定时自动放行 `View` 给游戏（同时兼容 Sunshine `back_button_timeout = 2000` 长按呼出 Guide 菜单）。
     * 先长按 `RB > 70 ms`（如奔跑中）再按 `View`：立即透传 `View`，不触发截图。
   - **作用域与开关**：仅在 headless Gamescope 会话生效（KDE 桌面模式自动透传并释放状态）；可通过环境变量 `SUNSHINE_SCREENSHOT_CHORD=off`（或 `0`/`false`/`none`）关闭。

验证：
- 修改前备份：`~/.local/share/sunshine-setup/screenshot-chord-backup-20261216/`。
- `gamescope/build-input-route.sh` 以 `-O2 -Wall -Wextra -Werror` 零警告通过，已原子替换 `gamescope/input-route.so`。
- 独立无头 Gamescope 自动化验证通过：`View→RB`、同时 `View+RB`、先松开 `View` 三组测试均精确产生 `1/1` 次 `F12` 且对 UHID `View/RB` 泄漏均为 `0`；短按 `View` `80 ms` 合成释放脉宽 `45.0 ms`；按住 `RB 150 ms` 后按 `View` 与长按 `View 360 ms`（`300.1 ms` 透传）均零误触并正常透传；`libvirtualhid Keyboard` `KEY_A` 回归测试通过（`1/1`）。
- 已在无游戏运行（`game_running: false`）下重启 `app-dev.lizardbyte.app.Sunshine.service`（`ActiveState=active`、`SubState=running`、`NRestarts=0`），`journalctl` 确认 `[sunshine-input] Capture source routing ready: Gamescope` 等全部勾子已加载，新版 `input-route.so` 已在线生效。


### 2026-12-17 消除串流多重限帧与 59.94/60 Hz 拍频冲突及提升合成/编码调度优先级

- **单一精确限帧与消除 NTSC 拍频漂移**：
  - `gamescope/stream_fps.py` 保留 `normalize_fps` 返回整数刷新率供 `gamescope -r` 使用，同时新增 `normalize_fps_limit` 为 `mangohud-stream.conf` 输出精确浮点限帧（例如 Sunshine 按 `16.683333 ms` 步进或客户端传递 `SUNSHINE_CLIENT_FPS=59` 时输出 `fps_limit=59.94006`），并将 `fps_limit_method` 从 `late` 切换为 `early`，避免 `60.00 Hz` 与 `59.94 Hz` 每 16.7 秒产生 1 帧相位溢出。
  - `gamescope/control.py` 与 `gamescope/run.py` 同步传递 `fps_limit`，并从 headless `gamescope` 启动参数移除冗余的 `--framerate-limit`，避免合成器额外对帧率做叠加节流。
- **合成与编码进程调度优先级提升**：
  - `gamescope/run.py` 与 `gamescope/private-session.py` 分别通过 `/usr/bin/nice -n -11` 启动 `gamescope` 与 `setpriv --no-new-privs /usr/bin/sunshine`（利用系统已有的 `@audio` / PAM `nice -11` 权限，同时保留 `--no-new-privs` 确保 `LD_PRELOAD=input-route.so:capture-shm.so` 正常工作）。
  - `gamescope/session-host.py` 启动时自动将自身及后续 Steam/游戏子进程优先级复位回 `nice 0`，防止游戏反过来抢占合成器调度优先权。
- **Steam 启动隔离与 Xbox 手柄状态机完善**：
  - `bin/steam-gaming` 与 `gamescope/session-host.py` 为无头 Gamescope 会话隔离 `XMODIFIERS` / `GTK_IM_MODULE` / `QT_IM_MODULE` / `SDL_IM_MODULE` 输入法环境变量，完善 SteamRT3 容器进程状态检测及首次启动重试逻辑。
  - `gamescope/input-route.c` 补充 `UHID_DESTROY` 槽位清理、Xbox 长按 `View` 后的干净 `Guide` 脉冲触发、Guide 摇杆漂移死区收敛，并将先按 `RB` 容差微调至 `180 ms`。
- 修改前备份：`~/.local/share/sunshine-setup/pacing-fix-backup-20261217/`。


### 2026-12-18 直连游戏退出自动结束串流会话 & Moonlight 连接按需刷新游戏列表

- **直连 Steam 游戏退出自动关闭当前 Sunshine 会话（`gamescope/watch-app.py`、`gamescope/sync-games.py`）**：
  - 新增 `gamescope/watch-app.py`，由 `gamescope/sync-games.py` 绑定为所有 `02.xx` 直连 Steam 游戏入口的前台 `cmd`（同时设置 `"auto-detach": false`、`"wait-all": false`；`00 Desktop (KDE)` 与 `01 Steam Big Picture` 保持手动退出）。
  - 监控目标游戏对应的 Steam `reaper SteamLaunch AppId=<appid>` 进程（显式忽略首次启动安装脚本 `Install=1` / `iscriptevaluator.exe`，并排除 `fossilize_replay`、`wineserver` 等非游戏进程）；游戏退出并持续 `3 s` 确认后自动以退出码 `0` 结束，触发 Sunshine 的 `controlBroadcastThread` 执行全部 `undo` 钩子（`control.py end-stream` 正常关闭串流 Steam / 恢复本地桌面 Steam、`sync-games.py --after-session` 刷新最近游玩排序）并向 Moonlight 发送正常终止包（`0x80030023`）自动关流；收到 `SIGTERM` 时立即退出以支持 Moonlight 手动退出零延迟。
- **Moonlight 拉取应用列表（`/applist`）时按需同步游戏库（零后台轮询）**：
  - `gamescope/private-session.py` 将 `SUNSHINE_SUPERVISOR_SOCK` 传入 Sunshine 进程，`gamescope/input-route.c` 在初始化读入后立即清理环境变量，并拦截 Sunshine 每次处理 `/applist` 时对 `apps.json` 调用的 `std::filesystem::last_write_time(path, ec)`，在真正 `stat` 前通过 UNIX socket 向 `run.py` 发送 `{"command":"sync-games"}`（带 `1 s` 节流、独立互斥锁与超时放行保护），使当次 `/applist` 即可读到最新游戏列表。
  - `gamescope/run.py` 与 `gamescope/sync-games.py` 新增 `sync-games` RPC 与 `OnDemandLibrarySync`（先用缓存 `stat()` 快速判断 `libraryfolders.vdf` 与 `appmanifest_*.acf` 变化，仅在已安装游戏集合真实变化且无活动串流会话时才更新 `apps.json`，忽略下载中状态，并通过 `.sync-games.lock` 文件锁串行化并发调用）。
- 修改前备份：`~/.local/share/sunshine-setup/library-watch-backup-20261218/`。
