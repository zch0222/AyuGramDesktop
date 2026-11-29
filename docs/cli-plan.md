# AyuGram Desktop CLI：设计方案

> 状态：P0–P3 的主体已经实现，Linux Debug 构建可编译、可 headless 启动；基础命令、参数拒绝、JobStore 和纯函数测试已通过。真实账号登录、下载、Ctrl+C 续跑和频道批量下载仍未完成验收。文中代码位置最初以 `dev` 分支提交 `0f2a31bb42` 为准，行号仅供定位。

## 当前实现偏差（验收中）

- `--proxy` 已实现，支持 `tg://socks` / `tg://proxy` 链接；非法链接以退出码 2 拒绝。
- `--attach`、`--test-dc` 和 `--engine takeout` 目前不会静默忽略，而是以退出码 2 明确报“not implemented yet”。
- Ctrl+C 已实现两段语义：任务运行中第一次等待当前文件结束，第二次立即以 130 退出。
- Linux CLI 模式会自动使用 Qt offscreen 平台；当前构建已显式链接 `QOffscreenIntegrationPlugin`，CLI 启动时不再探测 WebView/OpenGL，基础命令 stderr 为空。
- CLI 事件循环结束后会直接以记录的 CLI 退出码结束进程，避开无窗口/offscreen 场景下底层 GUI 栈的静态清理竞态；应用级 `closeApplication()` 仍会先执行。
- Linux Debug smoke test 已通过：`help` 退出码 0，未登录 `status` 退出码 3，`jobs list` 退出码 0，`--attach` / `--test-dc` / `--engine takeout` / 非法 `--proxy` 退出码 2，合法 `--proxy` 可被接受；连续 8 次无 `DISPLAY`/`WAYLAND_DISPLAY` 的 `status` 均为 3 且 stderr 为空。
- `-testagent` 纯函数与 JobStore 测试包已通过（10 个 stage，`SCENARIO_RESULT: PASS (failures: 0)`）；JobStore 覆盖 schema 初始化、job/item CRUD、预算和 forget。
- 已知阻塞：无账号的 `login --timeout 10` 已能活到超时计时点，但随后在网络栈关闭阶段仍发生 SIGSEGV；真实扫码登录和下载验收必须先解决该关闭期崩溃。

本文给出为 AyuGram Desktop 增加命令行（CLI）能力的完整方案，覆盖：

- 命令行二维码扫码登录（含两步验证密码）；
- 指定链接下载（公开/私有频道帖子、相册、评论、话题）；
- 频道视频（及其他媒体类型）批量下载；
- 指定频道 message id 区间批量下载；
- 防封号风控：以项目中已有的实现为基础，能直接调用的一律直接调用。

核心思路：**不另写 MTProto 客户端，而是让同一个 `AyuGram.exe` 以无窗口模式启动，复用现有的账号、会话、下载与限流栈，只在上面加一层很薄的命令编排和节奏控制。**

## 1. 目标与非目标

### 1.1 目标

| 能力 | 命令 |
|---|---|
| 二维码登录 / 退出 / 状态 | `login`、`logout`、`status` |
| 指定链接下载 | `download link <url>...` |
| 频道批量下载（默认视频） | `download channel <频道> --type video` |
| message id 区间下载 | `download channel <频道> --from-id A --to-id B`，或 `download range <起始帖链接> <结束帖链接>` |
| 中断后续跑 | `--resume`、`jobs list`、`jobs resume <id>` |

### 1.2 非目标（v1）

- 手机号 + 验证码登录。`auth.sendCode` 本身是高风控接口；二维码登录借用已登录的手机，风险更低。
- 注册新账号、发消息、转发、加群/加频道、批量解析用户名列表、抓取成员等写操作或扫描类行为。
- 多账号轮换以绕过限流。这正是风控要避免的模式。
- 字节级断点续传。`FileLoader` 失败或取消时会删除半成品，v1 只做文件级续跑：已完成的跳过，未完成的从 0 重下。
- HTTP 接口、守护进程。

## 2. 关键设计决策

1. **同一可执行文件 + 无窗口模式，而不是独立客户端。**
   CLI 复用 `MTP::Instance`、`Main::Domain/Account/Session`、`Data::Session`、`ApiWrap`、`Storage::DownloadManagerMtproto`，好处是：
   - 协议指纹与桌面版完全一致：`config.h` 中的 `ApiId`/`ApiHash`，`initConnection` 中的设备型号、系统版本、应用版本、layer；
   - 服务器限流（`FLOOD_WAIT_X` 等）、DC 迁移、CDN、file reference 刷新、非 Premium 限速都是现成逻辑；
   - 不引入 Telethon、Pyrogram、TDLib 等第三方栈。不同的 api_id 或不同的请求序列本身就是风控信号。
2. **独立数据目录、独立授权。**
   CLI 默认使用自己的工作目录（现有的 `-workdir` 机制），tdata、设置、`ayudata.db`、日志都与 GUI 分开，原因是：
   - tdesktop 的本地存储不支持多进程同时读写；
   - 同一个 auth key 在主 DC 上被两个进程同时使用，可能触发 `406 AUTH_KEY_DUPLICATED`（Telegram `/api/errors`）；
   - 单实例本地 socket 的名字由工作目录哈希得出（`Sandbox::start()`）。目录不同则互不干扰；目录相同则第二个进程会被检测到，正好用来禁止同一账号多进程并发。
3. **不创建任何窗口。**
   不构造 `Window::Controller`，会话以无窗口账号的形态运行。多账号场景下，非活动账号的 `Main::Session` 本来就是这样运行的。数据层里零散的 `Ui::show()` 在没有 `activePrimaryWindow()` 时是空操作（`boxes/abstract_box.cpp` 的 `internal::showBox()`）。
4. **新代码集中在 `Telegram/SourceFiles/ayu/cli/`，上游文件只留薄接缝。**
   本仓库定期合并 tdesktop 上游标签（例如 `Merge tag 'v7.2.9' into dev`），上游文件改得越少，合并成本越低。必须改动的上游文件按 AGENTS.md 的规则把 include 放进 `// AyuGram includes` 块。
5. **编排沿用 AyuSync 的"工作线程同步 + 主线程网络"模型。**
   `AyuForward::intelligentForward()` 在 `crl::async` 工作线程里顺序执行，用 `crl::on_main`/`crl::on_main_sync` 把网络与数据操作投递到主线程，再用 `TimedCountDownLatch` 等待结果（`ayu/features/forward/ayu_sync.cpp`）。CLI 任务完全照此组织：编排代码是直线式的，取消、超时、限速都容易插入。
6. **Windows 上 `AyuGram.exe` 保持 GUI 子系统，另加一个极小的控制台启动器 `AyuGramCli.exe`。**
   做法参照现有的 `Updater` 目标（`Telegram/CMakeLists.txt`）。
7. **默认最保守。**
   默认风控档位 `safe`，同时只下载 1 个文件，从不加入频道，不发已读和在线状态。

## 3. 总体架构

```text
AyuGramCli.exe（仅 Windows，控制台子系统，不依赖 Qt）
  └─ CreateProcess("AyuGram.exe" [-workdir <dir>] -cli <子命令与参数>)
     继承 stdio，等待结束并透传退出码

AyuGram.exe -cli ...
  Core::Launcher::processArguments()   识别 -cli（新增），关闭更新器
  Core::Sandbox::start()               单实例检查；CLI 下不弹崩溃/未启动窗口
  Core::Application::run()             公共初始化之后：cCliMode() → Cli::Start()
    Main::Domain / Main::Account / MTP::Instance / Main::Session   原样复用
    Cli::Controller（ayu/cli）
      ├─ QrLogin        intro_qr.cpp / intro_password_check.cpp / intro_step.cpp 的无 UI 版
      ├─ LinkResolver   Core::TryConvertUrlToLocal + qthelp::url_parse_params + ApiWrap::requestMessageData
      ├─ MessageSource  Api::PrepareSearchRequest / PrepareHistoryRequest / requestMessageData
      ├─ Downloader     AyuSync::loadDocumentSync / loadPhotoSync → DocumentData::save → DownloadManagerMtproto
      ├─ RateGovernor   新增：分类节奏、抖动、AIMD、预算、熔断
      └─ JobStore       sqlite_orm（用法同 ayu/data/ayu_database.cpp），tdata/ayucli.db
```

`download channel` 的一次典型执行：

```text
工作线程                                   主线程
resolve peer   ──[resolve 令牌]──────────▶ contacts.resolveUsername
循环取页       ──[page 令牌]─────────────▶ messages.search(filter, offset_id)
                                           → Api::ParseSearchResult → JobStore: pending
循环下载       ──[file 令牌 + 预算]──────▶ AyuSync::loadDocumentSync
                                           → DocumentData::save → DownloadManagerMtproto
限流 / 看门狗 / 熔断 → RateGovernor 决定：等待、降速，或存盘后退出
```

工作线程与主线程之间只通过一个桥接函数发请求：

```cpp
// ayu/cli/cli_sync.h（示意）
template <typename Request>
[[nodiscard]] Result<typename Request::ResponseType> RequestSync(
	not_null<Controller*> controller,
	Request &&request,
	RequestClass type);
```

在工作线程上先 `governor.acquire(type)`；再 `crl::on_main` 用 `Cli::Controller` 持有的 `MTP::Sender` 发出请求并加 `.handleFloodErrors()`；然后在 latch 上等待。收到 `FLOOD_WAIT_X` 时交给 `governor.onFlood(type, seconds)`，由它决定重试还是放弃。请求挂在 `MTP::Sender` 上，控制器销毁时在途请求随之取消，这是 AGENTS.md "API Request Callback Lifetime" 中的第 3 种做法。

建议新增的文件：

| 文件 | 职责 |
|---|---|
| `ayu/cli/cli_main.{h,cpp}` | `Cli::Enabled()`、`Cli::Start()`、退出码、`Cli::Controller` 生命周期 |
| `ayu/cli/cli_options.{h,cpp}` | 用 `QCommandLineParser` 解析子命令 |
| `ayu/cli/cli_console.{h,cpp}`、`cli_console_win.cpp` | 接入控制台、UTF-8/VT、进度行、无回显密码输入、NDJSON 输出 |
| `ayu/cli/cli_sync.{h,cpp}` | `RequestSync()` 等主线程/工作线程桥接 |
| `ayu/cli/cli_qr_login.{h,cpp}` | 二维码登录、两步验证、建立会话 |
| `ayu/cli/cli_terminal_qr.{h,cpp}` | 终端字符二维码与 PNG 输出 |
| `ayu/cli/cli_link_resolver.{h,cpp}` | 链接 → `HistoryItem` 列表 |
| `ayu/cli/cli_message_source.{h,cpp}` | 批量枚举 |
| `ayu/cli/cli_downloader.{h,cpp}` | 单条媒体下载、命名、校验 |
| `ayu/cli/cli_rate_governor.{h,cpp}` | 风控 |
| `ayu/cli/cli_job_store.{h,cpp}` | 任务清单与续跑 |
| `_other/cli_launcher_win.cpp` | `AyuGramCli.exe` 启动器 |

## 4. 启动与进程模型

### 4.1 命令行入口（`core/launcher.cpp`）

`Launcher::processArguments()` 目前把不认识的参数都放进 `"--"`，再转成 `gStartUrls`，也就是启动时要打开的链接。所以 CLI 参数必须显式截获：

- 在 `parseMap` 中加入 `{ "-cli", KeyFormat::AllLeftValues }`。`-cli` 之后的所有参数原样交给 CLI，不会被当成 URL。`-workdir`、`-debug` 等启动器参数仍写在 `-cli` 之前。
- 在 `settings.h/.cpp` 增加 `gCliMode`、`gCliArguments`，写法与 AyuGram 已加的 `gGhost` 相同。
- 识别到 `-cli` 时：
  - 调用 `Core::SetUpdaterDisabledAtStartup()`。此后 `UpdaterDisabled()` 为真，`Sandbox` 不创建 `UpdateChecker`，也不会先装更新再启动；
  - 没有显式给 `-workdir` 时，填入默认 CLI 目录：`<exe 目录>/cli-data/`，不可写则回落到用户数据目录下的 `AyuGram Desktop CLI/`；
  - Windows 上尽早接入控制台（§12）。
- 退出码：CLI 模式下 `Launcher::exec()` 返回 `Cli::ExitCode()`，而不是 `QApplication::exec()` 的 0。

### 4.2 `Core::Sandbox`

- `socketConnected()` 被调用，说明已有进程占用同一工作目录。CLI 模式下**不**发送 `CMD:show;`，而是打印"该数据目录正被另一个 AyuGram 进程使用"，以退出码 6 结束。这同时阻止了两个 CLI 进程操作同一账号。
- `singleInstanceChecked()`：CLI 模式下不创建 `NotStartedWindow`/`LastCrashedWindow`，改为向 stderr 输出原因，崩溃报告照常写入。
- `readClients()` 不需要改动；只有 §14 的附着模式才会用到其中的 `CTRL:` 分支。

### 4.3 `Core::Application::run()` 分支

保留（会话依赖它们）：`_notifications`、`startLocalStorage()`、字体与 `style::StartManager()`、`AyuInfra::init()` 中的 lang/database/ui settings/worker、`Ui::Emoji::Init()`、`refreshGlobalProxy()`、`startDomain()`。

跳过：`Window::Controller` 与 `_savedWindows`、`startTray()`、`startMediaView()`、`startShortcuts()`、`autoRegisterUrlScheme()`/`Platform::NewVersionLaunched()`、`MediaControlsManager`、OpenGL 崩溃提示，以及 `AyuInfra` 的 `initIcon()`/`initRCManager()`。

```cpp
// application.cpp run() 中、创建 Window::Controller 之前（示意）
if (cCliMode()) {
	startDomain();
	Cli::Start();
	return;
}
```

CLI 再套用 `Intro::details::PrepareSupportMode()`（`intro/intro_step.cpp`）已有的安静化设置：`anim::SetDisabled(true)`；关闭桌面通知、声音、任务栏闪烁；`session->settings().autoDownload() = Data::AutoDownload::Full::FullDisabled()`。

**无窗口审计。** `grep -rn "activePrimaryWindow()->\|_lastActivePrimaryWindow->" Telegram/SourceFiles` 命中 16 处，全部在 `core/application.cpp`。`run()` 内的随 CLI 分支一并跳过；其余位于 `eventFilter()`、`checkStartUrls()`、`openLocalUrl()`、`openCustomUrl()`、`preventOrInvoke()`、`switchDebugMode()`、`startMediaView()`，P0 阶段逐一确认在 CLI 模式下不可达，或补上空指针保护。另有 3 处 `activeWindow()->` 位于设置页、点击处理和媒体查看器，都是纯 UI 路径。

### 4.4 AyuGram 行为覆盖

`-ghost`（`cGhost()`）在 `AyuSettings` 加载时强制关闭已读、在线包、上传进度，同时**打开** `sendOfflinePacketAfterOnline`。后者会让 `AyuWorker` 每 3 秒检查自身在线状态并发送 `account.updateStatus(offline)`：用户手机在线时，会和手机反复争夺在线状态，CLI 不需要这个行为。因此 CLI 不直接用 `-ghost`，而是在同一位置加一组专用覆盖：

| 设置 | CLI 取值 | 原因 |
|---|---|---|
| `sendReadMessages` / `sendReadStories` | false | 下载不应产生已读 |
| `sendOnlinePackets` | false | 无窗口客户端本就不应上线 |
| `sendUploadProgress` | false | 不上传 |
| `sendOfflinePacketAfterOnline` | false | 不干扰用户其他设备的在线状态 |

## 5. 二维码登录

### 5.1 流程（`intro/intro_qr.cpp` 的无 UI 移植）

1. 取活动账号 `Core::App().domain().active()`。已有会话时提示已登录并退出；带 `--add-account` 时先 `Domain::addActivated(MTP::Environment::Production)` 新建账号。
2. 订阅 `account->mtpUpdates()`，收到 `updateLoginToken` 立即刷新令牌（同 `QrWidget::checkForTokenUpdate()`）。
3. 发送 `MTPauth_ExportLoginToken(ApiId, ApiHash, except_ids)`。`except_ids` 填本数据目录中已登录账号的 user id，按 API 语义用于防止同一账号重复登录；GUI 传空数组，事后再 `logOut()` 重复的账号。
4. 按结果分派（同 `QrWidget::handleTokenResult()`）：
   - `auth.loginToken{token, expires}`：渲染 `tg://login?token=<base64url>`，在 `expires - now` 秒后刷新；
   - `auth.loginTokenMigrateTo{dc_id, token}`：`setMainDcId(dc)`，再到该 DC 发 `MTPauth_ImportLoginToken`（同 `QrWidget::importTo()`）；
   - `auth.loginTokenSuccess{authorization}`：进入第 6 步。
5. 收到 `SESSION_PASSWORD_NEEDED` 时进入两步验证（§5.2）。
6. 完成登录，即 `intro/intro_step.cpp` 中 `Step::finish()`/`Step::createSession()` 的非 UI 部分：
   - `auth.authorizationSignUpRequired`：CLI 不支持注册，退出码 3；
   - 校验 `user.is_self()`；
   - `account->createSession(user, std::make_unique<Main::SessionSettings>())`；
   - `account->local().enforceModernStorageIdBots()`、`account->local().writeMtpData()`、`account->appConfig().refresh()`、`Local::sync()`。
7. 超时：`--timeout` 默认 300 秒。令牌约 30 秒过期，这期间约发 10 次 `exportLoginToken`，与 GUI 停留在二维码页时的请求量相同。

### 5.2 两步验证（`intro/intro_password_check.cpp` 的无 UI 移植）

- `MTPaccount_GetPassword` → `Core::ParseCloudPasswordState()`。没有当前算法或 SRP 参数时报错退出，与 `QrWidget::sendCheckPasswordRequest()` 一致。
- 密码来源：交互式无回显输入（Windows 用 `SetConsoleMode` 去掉 `ENABLE_ECHO_INPUT`，POSIX 用 `termios`），或 `--password-stdin`。**不接受用命令行参数传密码**，否则会留在 shell 历史和进程列表里。
- `Core::ComputeCloudPasswordHash(algo, password)` → `Core::ComputeCloudPasswordCheck(request, hash)` → `MTPauth_CheckPassword`，加 `.handleFloodErrors()`。这与 `PasswordCheckWidget::passwordChecked()` 相同：限流错误直接告诉用户，绝不自动重试。
- 错误处理照搬：
  - `PASSWORD_HASH_INVALID`/`SRP_PASSWORD_CHANGED`：提示重输；
  - `SRP_ID_INVALID`：在 `Core::kHandleSrpIdInvalidTimeout`（60 秒）内只重新拉取一次参数；
  - `PASSWORD_EMPTY`/`AUTH_KEY_UNREGISTERED`：回到二维码。
- 最多尝试 3 次，之后退出，避免被当作暴力破解。

### 5.3 本地密码

CLI 数据目录如果设置了本地密码，`startDomain()` 之后处于锁定状态。CLI 从 `--passcode-stdin` 或交互输入读取密码，直接调用已导出的 `Window::TryPasscode()`（`window/window_lock_widgets.h`）。它自带 `passcodeCanTry()` 的错误次数限流；成功后调用 `Core::App().unlockPasscode()`。

### 5.4 终端渲染

- 用与 `intro_qr.cpp` 相同的 `Qr::Encode()` 得到 `Qr::Data`（`size × size` 的模块矩阵）。每个字符表示上下两个模块（`▀ ▄ █` 和空格），四周留 4 个模块的静区。
- 默认用 ANSI 显式输出白底黑块，深色主题的终端也能扫。Windows 需要先 `SetConsoleOutputCP(CP_UTF8)` 并开启 `ENABLE_VIRTUAL_TERMINAL_PROCESSING`。
- 备选：`--qr ascii`（`##` 与空格）；`--qr png <file>`（`Qr::Generate()` → `QImage::save()`，适合 SSH 或不支持 Unicode 的终端）。
- 同时打印操作步骤，复用现有文案 `tr::lng_intro_qr_step1..3(tr::now)` 并去掉粗体标记（打开手机 Telegram → 设置 → 设备 → 连接桌面设备）。
- 令牌链接只在 stdout 是终端或显式给出 `--print-qr-link` 时输出，任何情况下都不写进日志文件。

```cpp
// 示意：两行模块合成一行字符
for (auto y = -kQuiet; y < data.size + kQuiet; y += 2) {
	for (auto x = -kQuiet; x < data.size + kQuiet; ++x) {
		const auto top = Dark(data, x, y);
		const auto bottom = Dark(data, x, y + 1);
		line += top ? (bottom ? u'█' : u'▀') : (bottom ? u'▄' : u' ');
	}
}
```

## 6. 链接解析

### 6.1 支持的形式

`Core::TryConvertUrlToLocal()` 已经把 `t.me`、`telegram.me`、`telegram.dog`、`<name>.t.me` 子域名和 `/s/` 预览链接统一成内部形式，CLI 只需处理两种结果：

| 输入示例 | 归一化结果 |
|---|---|
| `https://t.me/name/123`、`t.me/name/123?single` | `tg://resolve?domain=name&post=123[&single]` |
| `https://t.me/name/123?comment=456` | `tg://resolve?domain=name&post=123&comment=456` |
| `https://t.me/name/5/123`（话题） | `tg://resolve?domain=name&topic=5&post=123` |
| `https://t.me/c/1234567890/123` | `tg://privatepost?channel=1234567890&post=123` |
| `https://t.me/c/1234567890/5/123` | `tg://privatepost?channel=1234567890&topic=5&post=123` |

批量命令的目标还接受 `@name` 和 `-1001234567890`（Bot API 风格的 id）。

### 6.2 步骤

1. **解析 URL**：`Core::TryConvertUrlToLocal(url)`，再 `qthelp::url_parse_params(query, qthelp::UrlParamNameTransform::ToLower)`。校验规则沿用 `ResolveUsernameOrPhone()`/`ResolvePrivatePost()`：用户名必须匹配 `^[a-zA-Z0-9\._]+$`，`post` 必须满足 `IsServerMsgId()`。
2. **解析 peer**，即 `window/window_session_controller.cpp` 中 `SessionNavigation::resolveUsername()`/`resolveChannelById()` 的请求部分：
   - 先查缓存：`session.data().peerByUsername()`、`session.data().channelLoaded()`；
   - 再发请求：`MTPcontacts_ResolveUsername` → `processUsers/processChats` → `peerFromMTP`。私有链接用 `MTPchannels_GetChannels(inputChannel(id, 0))`，与 GUI 相同，只对已加入的频道有效，否则报"未加入该频道"；
   - 这两段代码在 UI 类里（失败时弹框），CLI 在 `cli_link_resolver.cpp` 中复制约 40 行请求代码，不重构上游；
   - 一次运行内对解析失败的用户名做负缓存，避免重复请求。
3. **取消息**：先查 `session.data().message(peer->id, msgId)`，没有则 `session.api().requestMessageData(peer, msgId, done)`。它会以 `kSmallDelayMs` 合批成一次 `channels.getMessages`。
4. **评论链接**：先 `messages.getDiscussionMessage(peer, post)` 拿到讨论组（GUI 在 `window_session_controller.cpp` 约 1273 行用的是同一个请求），再对讨论组 `requestMessageData(group, commentId)`。
5. **相册**：没有 `?single` 且 `item->groupId()` 非空时，请求 `[id-9, id+9]` 范围内的消息（相册最多 10 条且 id 连续），再取 `session.data().groups().find(item)->items`。
6. 得到 `std::vector<not_null<HistoryItem*>>`，交给下载器。

## 7. 批量枚举（MessageSource）

三种来源都基于 `data/data_search_controller.h` 中现成的请求构造与解析函数：

| 场景 | 现有函数 | 请求 | 每页 |
|---|---|---|---|
| 按媒体类型（默认视频） | `Api::PrepareSearchRequest()` + `Api::ParseSearchResult()` | `messages.search`，过滤器来自 `Api::PrepareSearchFilter()` | 100（`kSharedMediaLimit`） |
| 全部消息 | `Api::PrepareHistoryRequest()` + `Api::ParseHistoryResult()` | `messages.getHistory` | 50（`kHistoryLimit`） |
| 小区间 / 显式 id | `ApiWrap::requestMessageData()` | `channels.getMessages` | ≤100，见下 |

`--type` 映射到 `Storage::SharedMediaType`：`video→Video`、`photo→Photo`、`photo-video→PhotoVideo`、`document→File`、`audio→MusicFile`、`voice→VoiceFile`、`round→RoundFile`、`gif→GIF`。`all` 走 history 扫描，再用 AyuGram 的 `mediaDownloadable()` 过滤掉网页预览、投票、位置等不可下载的媒体。

分页规则：

- 一律从新到旧（`Data::LoadDirection::Before`）。起点是 `--to-id + 1`，未指定时是 `ServerMaxMsgId - 1`。
- **不能传 0**：`messageId == 0` 时 `PrepareSearchRequest()` 使用 `kFirstSharedMediaLimit = 0`，只返回总数不返回消息。函数内部会把 offset 钳到 `0x3FFFFFFF`。
- 停止条件：本页为空；本页最小 id 小于 `--from-id`；早于 `--since`；达到 `--limit`。
- id 区间：结果按 `from ≤ id ≤ to` 过滤。区间不超过 300 条时直接用显式 id 来源，请求数为区间长度除以 100 向上取整，最精确。
- **显式 id 必须按每批 ≤100 个喂给 `requestMessageData()`**，等这一批回调全部返回再喂下一批，因为 `resolveMessageDatas()` 会把所有待取 id 放进同一次 `channels.getMessages`。
- 日期在客户端过滤。`PrepareSearchRequest()` 把 `min_date`/`max_date` 写死为 0，为了直接复用而不去改它。
- 话题：使用 `PrepareSearchRequest()` 的 `topicRootId` 参数。
- 每取一页，先向 `RateGovernor` 申请 `page` 令牌，并以 `.handleFloodErrors()` 发送（§9）。
- 枚举结果先以 `pending` 状态写入 JobStore，同时保存游标 `cursorOffsetId`，然后才开始下载。中途中断不需要重新枚举。

## 8. 下载执行（Downloader）

### 8.1 文档（视频、文件）

直接复用 `AyuSync::loadDocumentSync(session, document, item->fullId(), cancelled)`，它已经实现了：

- 已有完整文件（`document->filepath(true)` 存在且大小正好等于 `document->size`）时直接返回，不访问网络；
- 同一文档并发下载去重（`RegisterDocumentDownload()`）；
- 在主线程调用 `DocumentData::save(origin, path)`，通过 `documentLoadProgress()` 等待完成，并校验最终大小；
- 取消回调与超时（`kDocumentDownloadTimeout`，15 分钟）。

需要的改动都在 AyuGram 自己的文件里，不涉及上游：

- 增加可选参数 `targetPath`。现在路径来自 `Core::App().settings().downloadPath()`（`pathForSave()` + `NextDocumentPath()`）；参数为空时行为不变，`AyuForward` 不受影响。
- 取消或超时时真正停止下载。现在只是停止等待，底层 `DocumentData` 的下载仍在继续；改为在主线程调用 `document->cancel()`。
- 固定超时改为进度看门狗。大视频在慢速网络或被非 Premium 限速时会超过 15 分钟，改成"连续 N 秒没有进度才算失败"。
- 返回带原因的结果（完成、取消、超时、失败），而不只是空字符串。

`DocumentData::save()` 之下是 `mtpFileLoader`/`StreamedFileDownloader` 和 `Storage::DownloadManagerMtproto`。分片并发、DC 会话数、CDN、file reference 刷新都由它们处理（§9.2）。

### 8.2 图片

复用 `AyuSync::loadPhotoSync()`（`Data::PhotoSize::Large` + `PhotoMedia::saveToFile()`），做同样的路径参数和返回值改造。它现在用 `(void)` 丢弃等待结果，AGENTS.md 不允许新代码这样写，改造时一并返回状态。

### 8.3 命名与落盘

- 默认文件名模板为 `{peer}/{msg_id}_{filename}`。可用变量：`{peer}`（`@name` 或 `c<id>`）、`{peer_id}`、`{msg_id}`、`{date:yyyyMMdd}`、`{group_id}`、`{filename}`、`{ext}`、`{doc_id}`、`{dc}`。
- `{filename}` 来自 `AyuSync::documentFileName()`：有原始文件名时经过 `base::FileNameFromUserString()` 清洗，没有时生成 `video_<dc>_<id>.mp4` 之类的名字。
- 重名用 `filedialogNextFilename()` 处理，与 AyuSync 一致。
- 跳过规则：JobStore 中已是 `done`，且文件存在、大小一致；或者目标位置已经有大小一致的文件。
- 去重（默认开启）：同一个 `document->id` 在一个任务里只下载一次（频道里常有重复转发），其余条目记为 `skipped:duplicate` 并指向已下载的文件。
- 下载前用 `QStorageInfo` 检查剩余空间是否大于文件大小加余量。
- 可选 `--write-meta`：在同目录写 `meta.ndjson`，记录 id、日期、说明文字、浏览数、转发来源。

### 8.4 并发

- 默认同时下载 1 个文件。单个文件已经能用满 `DownloadManagerMtproto` 的能力（每个 DC 最多 8 个会话，每个会话最多 16 个在途分片），多开文件主要是增加请求量。
- `--parallel N` 上限为 3，并且不超过服务器在 appConfig 中下发的 `small_queue_max_active_operations_count` / `large_queue_max_active_operations_count`（小文件、大文件两个队列，分界以 Telegram `/api/files` 为准）。该文档要求按这两个值限制每个 DC 的并行下载数；客户端目前没有读取它们，CLI 用 `session.appConfig().get<int>()` 读取，服务器没下发时用 CLI 默认值。

### 8.5 进度与取消

- 每 500ms 读取 `document->loadOffset()` 与 `document->size`，在 stderr 刷新进度行；`--json` 时输出限频的 `progress` 事件。
- 第一次 Ctrl+C：设置取消标志，`loadDocumentSync()` 的 `cancelled` 回调生效，主线程调用 `document->cancel()`；当前条目回到 `pending`，JobStore 落盘后以退出码 130 结束。第二次 Ctrl+C：立即退出。

## 9. 风控设计

### 9.1 原则

1. **说话方式和官方桌面客户端完全一样**：同一协议栈、同一 api_id、同一设备信息，不伪造、不改写。
2. **服从服务器信号**：遵守服务器给出的每一次等待，并据此放慢后续节奏，而不是等完这一次就恢复原速。
3. **宁停勿冲**：等待过长或账号状态异常时，存盘后立即停止，下次再续。
4. **只读**：不发消息、不加群、不点赞、不已读。

需要说明：Telegram 不公开具体阈值，任何客户端方案都不能保证不被封号。下面的数值是可配置的保守经验值，不是官方限额。Telegram 文档也没有说 takeout 会话享有更宽松的限流（§13）。

### 9.2 分层：现有实现与 CLI 中的用法

| 层 | 现有实现（直接复用） | CLI 中的用法 |
|---|---|---|
| L0 协议指纹 | `MTP::Instance`：`config.h` 的 `ApiId`/`ApiHash`，`initConnection` 的设备型号、系统版本、应用版本、layer | 原样使用，不提供修改设备信息的选项 |
| L1 服务器限流 | `Instance::Private::onErrorDefault()`（`mtproto/mtp_instance.cpp`）：`FLOOD_WAIT_X`、`FLOOD_PREMIUM_WAIT_X`、`SLOWMODE_WAIT_X`（X<3）按 X 秒精确延迟后重发；5xx 和负错误码从 1 秒起翻倍退避，约 64 秒封顶 | 文件分片保持默认的 `FailSkipPolicy::Simple`，由 MTP 层自动等待；枚举、解析类请求加 `.handleFloodErrors()`，让 `RateGovernor` 拿到秒数（§9.3） |
| L1′ 自行处理限流的先例 | `DeleteMyMessagesAfterConfirm()`（`ayu/ui/context_menu/context_menu.cpp`）：`.handleFloodErrors()`，等待 X 秒，批次之间加 `500 + RandomValue() % 500` ms 抖动；`ResolveFilterBackupPeers()`（`ayu/features/filters/filters_utils.cpp`）：逐个解析，遇到限流暂停 20 秒；`PasswordCheckWidget`：限流时直接提示用户 | `RateGovernor` 把这三种写法统一成一套带参数的实现 |
| L2 下载自适应 | `Storage::DownloadManagerMtproto`：每个 DC 的会话数 1→8（`kStartSessionsCount`/`kMaxSessionsCount`）；每个会话在途 4→16 个 128KB 分片（`kStartWaitedInSession`/`kMaxWaitedInSession`）；单次请求超过 8 秒记为超时（`kBadRequestDurationThreshold`），累计 4 次超时减少一个会话（`kRemoveSessionAfterTimeouts`）；空闲 15 秒回收会话（`kKillSessionTimeout`） | 不自己做分片并发，CLI 只控制同时进行的文件数 |
| L2′ 非 Premium 限速 | `_nonPremiumDelayedRequests` → `DownloadMtprotoTask::subscribeToNonPremiumLimit()` → `session.downloader().nonPremiumDelays()` | 提示一次"被非 Premium 限速"，并把并行文件数降为 1：限速时多开只会多发请求 |
| L3 引用刷新与迁移 | `DownloadMtprotoTask::normalPartFailed()` 遇到 `FILE_REFERENCE_*` 时调用 `ApiWrap::refreshFileReference(origin)`；`FILE_MIGRATE`、CDN 重定向 | 每次下载都传入 `item->fullId()` 作为 `Data::FileOrigin`，保证能刷新 |
| L4 请求合批 | `ApiWrap::requestMessageData()` 以 `kSmallDelayMs` 合并成一次 `channels.getMessages` | 显式 id 每批不超过 100 个 |
| L5 熔断信号 | `MTP::Instance::frozenErrorReceived()`、`Main::Session::frozen()`（含 `appealUrl`）；401 全局失败处理（登出） | 账号冻结、被登出、`PEER_FLOOD` 时立即停止 |
| L6 并发与身份 | 单实例本地 socket（按工作目录哈希命名） | 一个数据目录只允许一个进程；不支持多账号轮换 |
| L7 行为卫生 | `cGhost()` 覆盖；`PrepareSupportMode()` 关闭通知与自动下载 | CLI 专用覆盖（§4.4） |

### 9.3 `Cli::RateGovernor`

经由 CLI 发出的每个请求都先调用 `acquire(RequestClass)`。等待发生在工作线程上，不阻塞主线程。

**请求分类与默认节奏**（每次间隔在区间内均匀随机，即抖动）：

| 类别 | 包含的请求 | safe | normal | fast |
|---|---|---|---|---|
| `resolve` | `contacts.resolveUsername`、`channels.getChannels`、`messages.getDiscussionMessage` | 8–15 秒，每小时 ≤20 次 | 3–6 秒，每小时 ≤60 次 | 1–2 秒 |
| `page` | `messages.search`、`messages.getHistory`、`channels.getMessages` | 2–3.5 秒 | 1–2 秒 | 0.5–1 秒 |
| `file` | 开始下载一个新文件 | 1.5–4 秒 | 0.5–2 秒 | 0.2–0.8 秒 |

**AIMD 自适应**（每个类别单独计算）：

- 收到 `FLOOD_WAIT_X`：等待 X 秒再加 1–5 秒抖动；该类别的间隔乘 2（上限 60 秒）；连续成功计数清零。
- 连续成功 50 次：间隔乘 0.8，不低于档位下限。
- X 超过档位阈值（safe 300 秒，normal 900 秒，fast 3600 秒）：不再等待，把 `resumeNotBefore = now + X` 写入 JobStore，以退出码 5 结束。下次启动时如果还没到这个时间，拒绝运行（`--ignore-cooldown` 可以强制）。社区普遍观察到，反复触发限流会让后续等待越来越长（官方没有给出公式），这一条就是为了避免越等越久。

**MTP 层静默等待的兜底。** `onErrorDefault()` 对任意长的 `FLOOD_WAIT` 都会静默等待（`if (secs >= 60) return false;` 这一行被注释掉了），文件分片上的长时间等待对上层不可见。因此下载器要加看门狗：单个文件连续 120 秒（safe）没有进度，就取消这个文件、标记重试、冷却 60 秒；同一任务累计 3 次则停止任务。

**预算**（滚动 24 小时，按账号统计，记录在 JobStore）：

| 档位 | 文件数 | 流量 |
|---|---|---|
| safe | 500 | 20 GB |
| normal | 2000 | 80 GB |
| fast | 不限（启动时警告） | 不限 |

用完预算时存盘，以退出码 5 结束，并提示什么时候可以续跑。

### 9.4 错误分类

| 错误 | 处理 |
|---|---|
| `FLOOD_WAIT_X`（枚举、解析） | AIMD 等待；超过阈值则存盘退出（5） |
| `FLOOD_PREMIUM_WAIT_X`（下载） | MTP 层自动重发；CLI 把并行数降为 1，提示一次 |
| 5xx、负错误码 | MTP 层自动退避；文件卡住时由看门狗处理 |
| `FILE_REFERENCE_*` | 下载层按 origin 自动刷新 |
| `CHANNEL_PRIVATE`、`CHANNEL_INVALID`、`CHAT_FORBIDDEN` | 跳过这个链接或任务，并报告 |
| `MSG_ID_INVALID`、空消息 | 跳过这一条 |
| `USERNAME_NOT_OCCUPIED`、`USERNAME_INVALID` | 跳过，本次运行内负缓存 |
| `PEER_FLOOD` | 账号已被反垃圾限制：立即停止全部任务（5） |
| `FROZEN_METHOD_INVALID` / `Session::frozen()` | 停止（5），打印申诉链接 |
| `AUTH_KEY_UNREGISTERED`、`SESSION_REVOKED`、`USER_DEACTIVATED*` | 停止（3），提示重新登录 |
| 连续 10 个未分类错误 | 停止（4） |

### 9.5 CLI 刻意不做的事

- 不自动加入频道。私有链接要求账号事先已经加入；加入频道本身就受严格限制（`CHANNELS_TOO_MUCH`、限流）。
- 不批量解析用户名列表。safe 档下一次运行出现超过 20 个不同的用户名时，需要加 `--i-know` 确认。
- 不修改设备信息，不轮换账号，不在同一账号上开多个进程。
- 网络出口保持稳定：沿用 CLI 数据目录自己的代理设置（`Core::Settings::proxy()`），可以用 `--proxy tg://socks?...` 导入。不建议频繁更换 IP 或地区。

## 10. 任务存储与续跑（JobStore）

使用仓库已内置的 sqlite_orm（`ayu/libs/sqlite/sqlite_orm.h`），写法与 `ayu/data/ayu_database.cpp`（`./tdata/ayudata.db`）一致，库文件放在 CLI 数据目录下的 `./tdata/ayucli.db`。

```text
jobs   (id, kind[link|channel|range], peer_id, params_json, cursor_offset_id,
        state[running|cooldown|done|failed], resume_not_before, created_at, updated_at)
items  (job_id, peer_id, msg_id, media_kind, media_id, size, path,
        state[pending|done|skipped|failed], attempts, last_error)
        UNIQUE(peer_id, msg_id, media_id)
budget (account_id, day_bucket, files, bytes)
```

- `download ... --resume` 或 `jobs resume <id>`：跳过状态为 `done` 且文件大小一致的条目；`pending` 和重试次数少于 3 的 `failed` 条目从 0 字节重新下载。
- 不跨进程缓存 peer：频道需要 access hash 才能构造 `inputChannel`。v1 每次运行对每个频道最多解析一次，开销可以忽略。

## 11. 命令行界面

```text
AyuGramCli [启动器参数] <命令> [选项]

启动器参数（写在命令之前，原样传给 AyuGram.exe）
  -workdir <dir>          CLI 数据目录
  -debug                  写 DebugLogs

全局选项
  --profile safe|normal|fast   风控档位（默认 safe）
  --json                       stdout 输出 NDJSON 事件，人类可读的日志走 stderr
  --proxy <tg://socks?...|tg://proxy?...>
  --passcode-stdin             从 stdin 读取本地密码
  --dry-run                    只解析、枚举，不下载

命令
  login [--add-account] [--timeout 300] [--qr ansi|utf8|ascii|png <file>]
        [--password-stdin] [--print-qr-link]
  logout
  status                                 账号、预算、冷却状态
  download link <url>... [--from-file <txt>] [--single] [--out <dir>] [--name <模板>]
  download channel <@name|链接|-100id>
        [--type video|photo|photo-video|document|audio|voice|round|gif|all]
        [--from-id N] [--to-id M] [--since YYYY-MM-DD] [--until YYYY-MM-DD]
        [--limit K] [--min-size 10M] [--max-size 2G] [--parallel 1..3]
        [--out <dir>] [--name <模板>] [--write-meta] [--resume]
  download range <起始帖链接> <结束帖链接> [选项同上]
  jobs list | jobs resume <id> | jobs forget <id>
```

PowerShell 示例：

```powershell
.\AyuGramCli.exe login
.\AyuGramCli.exe download link https://t.me/somechannel/1234 --out D:\tg
.\AyuGramCli.exe download channel @somechannel --type video --since 2026-01-01 --out D:\tg
.\AyuGramCli.exe download range https://t.me/c/1234567890/100 https://t.me/c/1234567890/250 --out D:\tg
```

NDJSON 事件（`--json`）：

```text
{"event":"login","user_id":123,"dc":2}
{"event":"item","job":7,"peer":"@somechannel","msg_id":1234,"state":"done","path":"D:/tg/@somechannel/1234_a.mp4","bytes":10485760}
{"event":"progress","job":7,"msg_id":1235,"done":5242880,"total":20971520}
{"event":"flood","class":"page","seconds":27}
{"event":"summary","job":7,"done":41,"skipped":3,"failed":0,"bytes":904857600}
```

退出码：

| 退出码 | 含义 |
|---|---|
| 0 | 成功 |
| 1 | 内部错误 |
| 2 | 参数错误 |
| 3 | 未登录、登录失败、会话被撤销 |
| 4 | 部分条目失败 |
| 5 | 风控停止（长时间限流、预算用尽、账号冻结、`PEER_FLOOD`），可稍后续跑 |
| 6 | 数据目录被其他进程占用 |
| 130 | 用户中断 |

## 12. Windows 控制台方案

`AyuGram.exe` 是 `WIN32` 子系统程序（`add_executable(Telegram WIN32 MACOSX_BUNDLE)`）。从 cmd 或 PowerShell 直接启动时，shell 不等它结束，也不会把 stdout 接到当前控制台。如果改成控制台子系统，又会给每个 GUI 用户弹出黑窗，不可取。方案如下。

**`AyuGramCli.exe`**：新目标，控制台子系统，约 100 行，不依赖 Qt，照 `Updater` 的写法使用 `init_non_host_target()`。

1. 找到同目录的 `AyuGram.exe`，按 `CommandLineToArgvW` 的转义规则拼出 `[-workdir ...] -cli <参数>`；
2. `CreateProcessW(..., bInheritHandles = TRUE)`，用 `STARTF_USESTDHANDLES` 传入自己的三个标准句柄，重定向到文件或管道时同样有效；
3. `SetConsoleCtrlHandler(nullptr, TRUE)`：启动器自己忽略 Ctrl+C，让子进程完成优雅退出；
4. `WaitForSingleObject` 之后用 `GetExitCodeProcess` 透传退出码。

**子进程侧**（`cli_console_win.cpp`，CLI 模式最早期调用）：

- `AttachConsole(ATTACH_PARENT_PROCESS)`，挂到启动器的控制台上，这样 Ctrl+C 才能送达；
- 继承来的标准句柄有效（`GetFileType` 不是 `FILE_TYPE_UNKNOWN`）就直接使用，否则打开 `CONOUT$`/`CONIN$`；
- `SetConsoleOutputCP(CP_UTF8)`，开启 `ENABLE_VIRTUAL_TERMINAL_PROCESSING`；
- `SetConsoleCtrlHandler(...)`：回调运行在系统线程上，只用 `crl::on_main` 投递 `Cli::Controller::requestStop()`。

不经过启动器、直接运行 `AyuGram.exe -cli ...` 也能工作（会尝试 `AttachConsole`），只是 shell 不会等待，适合计划任务这类不需要交互的场景。

**macOS / Linux**：直接运行 `AyuGram -cli ...`（macOS 上是 `AyuGram.app/Contents/MacOS/AyuGram`）。`SIGINT`/`SIGTERM` 通过 self-pipe + `QSocketNotifier` 投递到主线程。Linux 无显示环境下 `QApplication` 需要平台插件：`DISPLAY` 和 `WAYLAND_DISPLAY` 都没有时，CLI 设置 `QT_QPA_PLATFORM=offscreen`。静态链接的 Qt 是否包含 offscreen 插件**待验证**；如果没有，文档要求改用 `xvfb-run`。

## 13. 可选引擎：takeout 导出（复用 Export 模块）

`export/` 是 Telegram 自带的"导出聊天记录"实现，Telegram 文档 `/api/takeout` 把 tdesktop 的这部分代码列为参考实现。它完全不依赖 UI：

```cpp
auto controller = std::make_unique<Export::Controller>(
	&session->mtp(),
	channel->input());
// Settings：singlePeer、singlePeerFrom/Till（日期）、
// media.types = Video、media.sizeLimit、format = Json、path = --out
controller->startExport(settings, environment);
controller->state() | rpl::on_next(/* ProcessingState / ApiErrorState / FinishedState */);
```

- 优点：这是 Telegram 文档化的批量导出路径（`account.initTakeoutSession`，之后每个请求都包在 `invokeWithTakeout` 里，`upload.getFile` 也必须包）；file reference、`LOCATION_INVALID` 等异常都已处理；`export_api_wrap.cpp` 使用 1MB 分块、3 个并发请求。
- 限制：
  - 只支持日期区间，不支持 message id 区间；
  - 输出是导出格式（`result.json` + `video_files/`）；
  - 不能跨运行续传；
  - 发起时服务器可能返回 `TAKEOUT_INIT_DELAY_X`：出于安全原因延迟 X 秒，并通知该账号的所有设备。CLI 打印等待时间，以退出码 5 结束。
- 官方文档没有说 takeout 的限流更宽松。所以它在 CLI 中只是整频道归档的可选引擎（`download channel ... --engine takeout`），不是默认路径，也不能代替 §9 的风控。

## 14. 可选：附着到正在运行的 GUI

上游已经有一个本地自动化控制通道：另一个进程向单实例 socket 发送 `CTRL:<命令>;`，`Sandbox::readClients()` 把它交给 `Core::HandleExternalControl()`，结果以 `DATA:<base64(JSON)>;` 返回。这个通道受 `automation.enabled` 开关保护，首次使用要求用户在 GUI 中确认（按钮顺序随机）。

可以在这个通道上增加 `download-link:<url>`、`download-status` 等命令，由 GUI 进程用同一套 `Cli::Downloader`/`RateGovernor` 执行。这种模式**不产生新的授权**，直接使用用户长期在用的 GUI 会话，是风险最低的形态；代价是 GUI 必须开着。CLI 侧用 `--attach` 选择这种模式，socket 的同步读写可以照搬 `Sandbox::stopRunningInstance()` 的写法。

## 15. 改动清单

| 文件 | 改动 | 估计行数 |
|---|---|---|
| `Telegram/SourceFiles/settings.h/.cpp` | `gCliMode`、`gCliArguments` | ~6 |
| `core/launcher.cpp` | `-cli` 参数、默认 workdir、关闭更新器、接入控制台、返回 CLI 退出码 | ~25 |
| `core/sandbox.cpp` | 拒绝第二实例；不弹崩溃/未启动窗口 | ~20 |
| `core/application.cpp` | `run()` 分支，以及审计出来的空指针保护 | ~15+ |
| `ayu/ayu_settings.cpp`、`ayu/ayu_infra.cpp`（AyuGram） | CLI 行为覆盖；跳过图标与 RC | ~15 |
| `ayu/features/forward/ayu_sync.{h,cpp}`（AyuGram） | 目标路径、真正取消、进度看门狗、结果类型 | ~50 |
| `Telegram/CMakeLists.txt` | 加入 `ayu/cli/*`；Windows 上的 `AyuGramCli` 目标 | ~40 |
| 新增 `ayu/cli/*`、`_other/cli_launcher_win.cpp` | 本方案主体 | ~2500 |

## 16. 分阶段实施

| 阶段 | 内容 | 验收 |
|---|---|---|
| P0 骨架 | `-cli` 解析、无窗口分支、控制台与启动器、Ctrl+C、退出码、`status` | 在已登录的数据目录上 `status` 能输出账号信息；GUI 同时运行时互不影响 |
| P1 登录 | 二维码登录、两步验证、本地密码、`logout`、终端/PNG 二维码 | 有、无两步验证各能登录成功；令牌过期能刷新；DC 迁移正常 |
| P2 单链接下载 | `loadDocumentSync` 改造、LinkResolver、`download link`、RateGovernor 基础版、JobStore | §6.1 中所有链接形式；相册；未加入的私有频道给出明确错误 |
| P3 批量 | MessageSource、`download channel/range`、过滤、续跑、预算、NDJSON | 中断后续跑不重复下载；遇到限流时 AIMD 生效 |
| P4 可选 | takeout 引擎、`--attach`、字节级续传 | 按需 |

## 17. 测试与验证

- **纯函数测试**：链接归一化表（§6.1 每一行加上非法输入）、`--type` 映射、命名模板与文件名清洗、`RateGovernor` 状态机（输入模拟的 `FLOOD_WAIT` 序列，断言间隔变化和退出决策）。
- **测试服务器**：tdesktop 支持 `MTP::Environment::Test`。开发期 CLI 提供 `--test-dc`（`Domain::add(MTP::Environment::Test)`），在测试 DC 上验证登录与下载，不拿真实账号冒险。
- **复用现有测试设施**：按 AGENTS.md，调试设施放在 `Telegram/SourceFiles/test/`，生产代码不加 `#ifdef _DEBUG`。`test_rpc_retry.h` 的 `Test::RpcRetryProbe()` 能观察 MTP 层对 5xx 和负错误码的自动重发；`test_transfer.h` 能观察文档下载的完成与失败。
- **手工测试矩阵**：两步验证密码连错 3 次；二维码超时；Ctrl+C 中断后 `--resume`；非 Premium 限速提示；账号冻结路径（无法真实模拟，用错误分类的单测覆盖）。
- 只构建 Debug（AGENTS.md：不要构建 Release）。

## 18. 待确认事项

1. **默认数据目录**：使用独立目录（本方案默认），还是允许在 GUI 关闭时复用 GUI 的 tdata？后者不产生新授权，但两边不能同时运行。
2. **受保护内容**（禁止转发和保存的频道）：GUI 版 AyuGram 允许保存，CLI 沿用还是默认跳过？
3. **预算默认值**：§9.3 的数字是否符合实际的使用规模？
4. **发行方式**：`AyuGramCli.exe` 是否打进安装包和便携版压缩包？
5. **优先级**：风险最低的附着模式（§14）是否提前到 P2？
6. **CLI 输出语言**：本方案使用固定的英文文本，便于脚本解析；只复用现有 lang key（如 `lng_intro_qr_step1..3`），不新增 `lang.strings` 条目。

## 附录 A：引用的现有代码（以 `0f2a31bb42` 为准）

| 位置 | 内容 |
|---|---|
| `core/launcher.cpp:588-675` | `Launcher::processArguments()` |
| `core/sandbox.cpp:122-234` | `Sandbox::start()`，单实例 socket 名由工作目录哈希得出 |
| `core/sandbox.cpp:406-427` | `socketConnected()`：第二实例发送 `CMD:show;` |
| `core/sandbox.cpp:565-650` | `readClients()`：`CMD:`、`OPEN:`、`CTRL:` |
| `core/external_control.cpp:590` | `HandleExternalControl()` |
| `core/application.cpp:312-488` | `Application::run()` |
| `boxes/abstract_box.cpp:18-28` | 没有窗口时 `showBox()` 为空操作 |
| `intro/intro_qr.cpp:451-543` | 二维码令牌刷新、DC 迁移、两步验证入口 |
| `intro/intro_password_check.cpp:140-223` | SRP 校验与错误处理 |
| `intro/intro_step.cpp:49-60`、`166-266` | `PrepareSupportMode()`；`Step::finish()`/`Step::createSession()` |
| `window/window_lock_widgets.h:46` | `Window::TryPasscode()` |
| `core/local_url_handlers.cpp:570`、`767`、`1958` | `ResolveUsernameOrPhone()`、`ResolvePrivatePost()`、`TryConvertUrlToLocal()` |
| `window/window_session_controller.cpp:526-603` | `resolveUsername()`、`resolveChannelById()` |
| `apiwrap.cpp:657-754` | `requestMessageData()`、`resolveMessageDatas()` |
| `apiwrap.cpp:2863-2872` | `refreshFileReference()` |
| `data/data_search_controller.cpp:29`、`141`、`202`、`292`、`333` | `PrepareSearchFilter()`、`PrepareSearchRequest()`、`ParseSearchResult()`、`PrepareHistoryRequest()`、`ParseHistoryResult()` |
| `mtproto/mtp_instance.cpp:1379-1551` | `onErrorDefault()`：限流与 5xx 自动重发 |
| `mtproto/sender.h:77-123`、`mtproto/mtproto_response.h:43-58` | `FailSkipPolicy`、`IsFloodError()`、`IsDefaultHandledError()` |
| `storage/download_manager_mtproto.cpp:22-34`、`180-331` | 下载会话自适应 |
| `storage/download_manager_mtproto.cpp:822-838`、`925-942` | 非 Premium 限速信号；file reference 刷新 |
| `ayu/features/forward/ayu_sync.cpp:329-498` | `loadDocumentSync()`、`loadPhotoSync()` |
| `ayu/ui/context_menu/context_menu.cpp:81-167` | 批量删除：`.handleFloodErrors()` + 抖动 |
| `ayu/features/filters/filters_utils.cpp:230-291` | 逐个解析 + 限流暂停 |
| `ayu/ayu_settings.cpp:407-413`、`ayu/ayu_worker.cpp` | `cGhost()` 覆盖；离线包循环 |
| `export/export_api_wrap.cpp:712-772`、`1053-1111` | takeout 请求包装与会话初始化 |
| `export/export_manager.cpp:45-55`、`export/export_controller.h:115-145` | `Export::Controller` 的用法 |
| `main/main_session.h:95-103`、`297`；`mtproto/mtp_instance.h:145` | `FreezeInfo`、`Session::frozen()`、`frozenErrorReceived()` |
| `core/update_checker.h:19` | `SetUpdaterDisabledAtStartup()` |
| `Telegram/CMakeLists.txt:2705-2754` | `Updater` 目标（启动器的参照） |
