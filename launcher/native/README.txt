WUWA VR — 4.0.0 BETA / GAME 4.0
Release: beta-4-0-0 | VR build: game-4-0-0

Run WuWa-VR-Setup.exe, then open WuWa VR from the Start menu.
First VR installation needs internet; no separate Python install is needed.

01 Game: choose your Steam or Kuro installation. For Steam, select
   Wuthering Waves.exe if browsing and sign into Steam first.
02 WuWa VR: accept the account-risk notice and install 4.0.0 beta.
03 Headset or simulator: start your headset software and select a valid
   OpenXR runtime, or explicitly choose Use bundled simulator.
   Select Launch in VR. Steam opens through Steam; for Kuro, press Play.

Launch requires the current installed package's simulator or a valid headset
runtime. An older package's simulator or a missing/broken runtime blocks launch.
Close game and injector before switching. Updating never switches automatically.

The launcher app and VR package have separate update status. Update the app;
when it starts with the game closed, it installs a newer VR package for the
same game version by itself, and Back to ... in the VR mod row returns to the one you
had. Test builds are never replaced. Settings, backups, recordings and logs are
kept. Every published version is in Troubleshooting > Versions & updates.

L3 + R3 opens the WuWa VR menu (laser, gamepad or mouse); UEVR's full
settings: Menu > All settings (classic UEVR menu). Hold both triggers first,
then click R3 for the next view (full VR, stereo screen, mono theatre), or
hold R3 for 0.8 seconds for full VR. Release all controls before repeating.
PlayStation setup, input limitations and the complete controls are on the website: https://chronohaxx.github.io/wuwa-vr/
Automatic cinema is experimental, off by default, and untested with real
prerendered movies. Scene stalls, HUD reset and some rendering issues remain.

Use Troubleshooting to copy diagnostics, inspect stuck workers, repair or
prepare uninstall. Stop waiting does not close the game. Stopping verified
launcher workers requires explicit selection and confirmation. Game, Steam,
headset/runtime and injector processes are excluded. Close launcher only does
not claim that background work stopped. Developer tools holds recording.

The owner played the test builds behind 4.0.0 on game 4.0 in the headset (SteamVR, Kuro launcher copy, UHD download): the HUD and menus, turning the camera on the stereo screen and in mono theatre, and windows and signs on walls. An earlier test build of 4.0.0 was checked in the headset on 28 Dec 2026 (SteamVR, Kuro launcher copy): switching between full VR and the screens, freecam, the floor mirror on the Resonators screen and a few minutes of ordinary play. The exact build in this release was then checked on 29 Dec 2026: it starts and plays, the player ID stays hidden in a recording, a replayed quest shows its whole text, and the VR menu shows its pictures. Moved shortcuts were tried in a simulator only. Saving a camera height you set with a shortcut was only checked by automatic tests. The 4.0 story quest and the new area have not been played in VR yet; if something looks wrong there, please report it without spoilers. Not seen working on 4.0 in the headset yet: god rays. The Steam copy of 4.0 and the smaller HD and SD downloads have not been run yet. Version 1.2.6 and earlier were also played on a Meta Quest Pro with Virtual Desktop. Many dialogue close-ups still sit wider than the 2D shot.

The desktop launcher is MIT open source. Mod source changes are public;
upstream and community components retain their own licences. Read LICENSE.txt
and THIRD-PARTY-NOTICES.txt. VirusTotal reports are for exact file hashes and
are not safety or account-compatibility certificates.

Unofficial injection may trigger anti-cheat or account restrictions.
Not approved by Kuro Games. Do not disable security software.
Website: https://chronohaxx.github.io/wuwa-vr/
Source: https://github.com/ChronoHaxx/wuwa-vr

鸣潮 VR — 4.0.0 测试版 / 游戏 4.0

运行安装程序后，从开始菜单打开 WuWa VR。首次安装 VR 包需要网络，无需另装 Python。
01 选择 Steam 或库洛游戏；02 阅读风险提示并安装 4.0.0 beta；
03 启动头显软件并选择有效运行时，或明确选择内置模拟器，然后启动 VR。
Steam 通过 Steam 启动；库洛用户还需在库洛启动器点击开始游戏。

启动要求当前已选安装包的模拟器或有效的头显运行时。旧包模拟器、缺失或损坏的
运行时会阻止启动。切换前关闭游戏及注入器；更新应用不会自动更改运行时。
启动器应用和 VR 包分别显示版本与更新状态。更新应用后，在第 02 步明确选择
并安装新 VR 包。检查更新不会覆盖当前选择或主动回退。用户数据会保留。

L3 + R3 打开鸣潮 VR 菜单（激光、手柄或鼠标）；UEVR 完整设置：Menu > All settings (classic UEVR menu)。
先按住两个扳机，再点击 R3 切换下一视图（完整 VR、立体屏幕、单目影院），或按住 R3 0.8 秒回到完整 VR。
每次操作后松开全部按键。PlayStation 配置和完整限制见网站：https://chronohaxx.github.io/wuwa-vr/l/zh-Hans.html
自动影院为实验功能，默认关闭，真正的预渲染影片仍未验证。加载停顿、HUD
刷新和部分渲染问题仍未解决。

故障排查提供复制诊断、查看卡住任务、修复和准备卸载。停止等待不会关闭游戏。
只允许明确选择并确认停止已验证的启动器任务；游戏、Steam、头显运行时及
注入器不在停止目标内。仅关闭启动器窗口不表示后台任务已停止。
开发工具保存录像和高级诊断功能。

开发者已在头显中（SteamVR，库洛官方启动器版，UHD 资源包）用游戏 4.0 试玩了 4.0.0 之前的测试版：HUD 和菜单、在立体屏幕和单目影院中转动镜头，以及墙面上的窗户和招牌。随后于 2026 年 12 月 28 日在头显中（SteamVR，库洛官方启动器版）检查了 4.0.0 较早的测试版：在完整 VR 与屏幕视图之间切换、自由镜头、共鸣者界面的地面倒影、几分钟的正常游玩。随后于 2026 年 12 月 29 日检查了本次发布的版本：可以正常启动和游玩，录制的视频中玩家 ID 保持隐藏，重温任务时文字完整显示，VR 菜单中的图片正常显示。更改后的快捷操作只在模拟器中试过。用快捷操作设置的镜头高度能否保存，只经过自动测试。4.0 的剧情任务和新区域尚未在 VR 中试玩；如发现问题，反馈时请不要剧透。尚未在头显中于 4.0 上确认：体积光。Steam 版 4.0 以及较小的 HD 和 SD 资源包尚未运行过。1.2.6 及更早版本也曾用 Meta Quest Pro 配 Virtual Desktop 试玩。许多对话特写仍比 2D 镜头更远。
启动器采用 MIT 开源许可；模组改动源代码公开，上游组件保留各自许可。
病毒扫描报告针对精确文件哈希，不保证安全或账号兼容性。
非官方注入可能导致反作弊或账号限制，未经库洛批准。不要禁用安全软件。
