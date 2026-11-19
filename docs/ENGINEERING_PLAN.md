# crYGet 跨平台系统编程与工程能力技术方案

## 目标与边界

把 crYGet 建成可验证的 C++20 桌面系统工程作品：同一套任务语义驱动 Windows 与 Linux 界面；网络故障、取消、退出和媒体异常均能通过自动测试复现；每个可发布版本有可追溯的构建与测试结果。

现阶段维持 YouTube 公共 MP4 场景。先完善可靠性与隔离，再考虑增加平台或格式。不把“支持更多站点”作为架构改造的验收标准。

当前基线：`video_core.cpp` 负责解析及传输入口，`player.cpp` 嵌入 V8，`media_process.cpp` 合并 MP4；Linux 在 `main.cpp` 调度任务，Windows 在 `windows.cpp` 调度任务；两套 HTTP 后端分别使用 libcurl 与 WinHTTP。已有 CMake、四项 Linux 测试及 Windows UI 自检。2026 年 11 月的 Windows CI 曾报告 `GetPrototype()` API 不兼容；当前源码已移除此调用，但仍需由 Windows CI 验证完整构建。

## 架构目标

```text
Windows UI ─┐
            ├─ DownloadManager ─ TaskRepository
Linux UI ───┘        │
                     ├─ Extractor ─ PlayerSolver（隔离进程，后期）
                     ├─ Transfer ─ IHttpClient ─ CurlClient / WinHttpClient
                     └─ Muxer
```

依赖只能从 UI 指向应用层，再指向核心接口；平台 HTTP 实现、文件系统和日志位于最外层。界面不持有网络句柄，也不直接调用解析、传输或封装函数。解析器只返回元信息和候选流；调度器决定何时运行；传输器只写受控临时文件；封装器只处理经过校验的媒体文件。

### 最小接口契约

```cpp
struct VideoInfo { std::string id, title; std::vector<StreamOption> streams; };
struct StreamOption { std::string id, mime, codec; int height, fps; uint64_t size; };
struct TaskSnapshot { TaskId id; TaskState state; ErrorCode error; uint64_t done, total; };

struct HttpRequest {
    Url url;
    std::optional<ByteRange> range;
    std::chrono::milliseconds connect_timeout, read_timeout;
};
struct HttpResponseHead { int status; Headers headers; Url final_url; };

class IHttpClient {
public:
    virtual HttpResponseHead get(const HttpRequest&, ByteSink&, std::stop_token) = 0;
    virtual ~IHttpClient() = default;
};

class DownloadManager {
public:
    virtual TaskId enqueue(DownloadRequest) = 0;
    virtual void pause(TaskId) = 0;
    virtual void resume(TaskId) = 0;
    virtual void cancel(TaskId) = 0;
    virtual std::vector<TaskSnapshot> snapshot() const = 0;
};
```

`ByteSink` 只在工作线程调用，并且返回写入失败；`stop_token` 必须在连接、响应头读取、每个数据块和重试等待期间检查。事件回调只传不可变快照，不能把任务对象的可变引用交给 UI。实际接口应保持可测试的最小集合，避免在第一轮重构中引入通用网络框架。

### 状态机

```text
Pending → FetchingMeta → Ready → Downloading → Verifying → Merging → Completed
                           ↘ Failed       ↘ Failed       ↘ Failed
               Downloading → Pausing → Paused → Pending
               任意未完成态 → Canceling → Canceled
```

所有状态变化在 `DownloadManager::transition` 内完成；非法转换返回显式错误，不依靠 UI 按钮禁用来保证。`Completed`、`Canceled` 为终态；`Failed` 只能经 `retry` 回到 `Pending`。任务状态、进度和错误码在同一把锁或单线程事件循环中更新并生成快照。日志记录旧状态、新状态、任务 ID 和耗时，不记录完整媒体 URL。

错误码至少区分 `NetworkTimeout`、`ConnectionReset`、`RateLimited`、`UnavailableVideo`、`SignatureFailure`、`InvalidMedia`、`DiskFull`、`PermissionDenied`、`MergeFailure`、`Canceled`。底层保存技术细节，UI 按错误码提供本地化提示和下一步操作。当前基于异常文本的分类仅作为过渡层，最终应由错误发生处直接产生类型化错误。

## 工作包与顺序

### 0. 恢复双平台构建基线

1. 在 Windows CI 固定 Node/V8 SDK 版本，保留一个定期验证较新版本的非发布任务。验证当前 `Object.getPrototypeOf` 兼容性修复。
2. CI 分为 Linux、Windows 编译与测试门禁；两者都成功后才允许打包。发布由显式版本 Tag 驱动，避免每次推送 `main` 自动创建固定版本 Release。
3. 统一版本源：Tag `vX.Y.Z` 为发布输入，构建脚本从 Tag 推导文件名、安装包元数据和 SHA256；非 Tag 构建只上传测试 Artifact。
4. 增加 `CMakePresets.json`，列出可复现的 Linux 与 Windows 配置；README 写明所需 SDK、编译器及包版本。

验收：全新 CI 环境两平台均完成编译、单测、安装包构建与启动冒烟测试；Release 文件名、内部版本、Tag 和 SHA256 一致。Windows 运行验证不能由 Linux 交叉编译语法检查替代。

### 1. 抽取 DownloadManager 与任务状态机

1. 将两端 GUI 中的排队、并发槽位、重排、取消与重试规则迁入 `app/download_manager.*`；先用当前下载函数作为适配器，避免同时重写网络层。
2. 为每个任务建立稳定 ID，任务所有权归 Manager；线程由 Manager 持有并在退出时停止、等待。UI 只持有 ID 与快照。
3. 事件通过有界队列投递给 UI；频繁进度更新合并到每 100–250 ms 一次，状态变化不丢弃。关闭窗口时先停止接收新任务，再取消在途 I/O，等待线程和文件清理完成，最后销毁 UI 资源。
4. 以表驱动测试覆盖合法、非法转换及并发重排；Windows/Linux 的调度测试共用同一套用例。

验收：相同任务序列在两平台得到相同状态和顺序；快速取消、删除、关闭后无线程继续写磁盘；线程消毒器可运行的代码路径无数据竞争。

### 2. HTTP 抽象与网络故障注入

1. 为元信息请求和媒体 Range 请求分别定义请求/响应模型。统一重定向上限、HTTPS 允许策略、超时、取消、响应大小限制和错误映射；Windows 后端保留 WinHTTP，Linux 后端保留 libcurl。
2. 实现 `FakeHttpClient`，按请求序列返回指定状态、头、字节片段或中途断开。测试不连接真实 YouTube。
3. 增加本机 HTTP 测试服务器做端到端协议测试：200 代替 206、错误 `Content-Range`、长度不足、429 与 `Retry-After`、500、重定向过多、连接重置。
4. 只对幂等请求重试。429/5xx/超时采用有上限的指数退避与抖动；取消能立即打断等待。签名错误、无效流和权限错误直接失败。

验收：每个故障都有确定错误码；正式输出文件不会出现部分数据；取消延迟在测试环境的目标值内，例如 1 秒以内。

### 3. 断点续传、暂停与任务持久化

这三项作为同一工作包设计。使用每任务私有临时目录，存储 `manifest.json`（后续任务量增加时可改 SQLite）和已验证的分块文件。清单通过写新文件、刷新、原子替换提交；包含任务 ID、视频 ID、选定流标识、分块偏移、总长、源校验信息、临时路径与当前状态。签名 URL 不持久化；恢复时重新解析获取新地址。

恢复流程：读取清单 → 检查文件大小和分块校验 → 重新解析流 → 比对流身份、总长和 ETag/Last-Modified（如有）→ 请求剩余 Range → 验证每个 206 与 `Content-Range` → 合并 → 校验 → 原子发布。若流身份或资源校验不一致，丢弃旧片段并明确提示重新下载，绝不直接追加。暂停先请求停止当前网络操作，保留已验证片段，再将状态置为 `Paused`。取消清理私有临时目录；程序异常退出时由下次启动扫描恢复。

验收：43% 断连后只重下缺失片段；过期 URL 经重新解析继续；错误 Range 和资源变化不会产生损坏的正式文件；杀进程后能恢复任务列表与进度。

### 4. V8 隔离与 MP4 健壮性

先定义 `PlayerSolver` 的输入输出协议：输入仅为经大小限制的播放器脚本、签名参数和 `n` 参数；输出仅为变换结果或类型化错误。随后把 V8 迁入独立工作进程，父进程通过长度前缀 IPC 通信，并限制消息大小、执行时间、内存和子进程数。子进程异常退出或超时时，父进程回收资源并给任务返回 `SignatureFailure`，GUI 仍可运行。该阶段不得削弱现有 V8 看门狗和内存限制。

MP4 解析入口独立成无 GUI 依赖的库目标，加入 libFuzzer 目标，并用 ASan/UBSan 在 Linux CI 定期运行固定语料与回归样本。重点覆盖 Box 长度、嵌套深度、整数溢出、截断文件和合并时偏移修正。模糊测试报告需要附崩溃输入与最小复现。

验收：恶意或异常脚本导致的工作进程崩溃不影响 GUI；超时能终止进程；模糊测试语料在消毒器下无崩溃和越界。

## 测试与发布矩阵

| 层级 | Linux | Windows | 发布门槛 |
| --- | --- | --- | --- |
| 核心单测、状态机、Fake HTTP | 每次 PR | 每次 PR | 必须通过 |
| MP4 合并与播放器回归 | 每次 PR | 每次 PR | 必须通过 |
| 本机 HTTP 故障模拟 | 每次 PR | 每次 PR | 必须通过 |
| GUI 启动、取消、退出冒烟 | 每次 PR | 每次 PR | 必须通过 |
| ASan/UBSan、短时 Fuzz | 定期及发布前 | 可选 | 发布前无已知崩溃 |
| 真实公开视频下载 | 定期人工或受控任务 | 定期人工或受控任务 | 正式版人工确认 |

真实站点测试只能补充协议与模拟测试，因为上游接口和网络环境会变化。发布版本应附构建环境、依赖版本、测试结果、已知限制和 SHA256。第三方组件清单及项目顶层许可证须在正式稳定发布前明确。

## 建议里程碑

| 里程碑 | 交付物 | 退出条件 |
| --- | --- | --- |
| M0，1–2 周 | 双平台 CI、版本生成、发布门禁 | Windows/Linux 绿色且测试安装包可启动 |
| M1，2–3 周 | Manager、状态机、统一任务测试 | 两端调度行为一致，退出无后台写入 |
| M2，2–3 周 | IHttpClient、Fake 与本机故障测试 | 典型 200/206/429/断连故障可复现并正确分类 |
| M3，3–5 周 | 持久化、暂停、续传 | 断连与重启恢复通过，输出校验正确 |
| M4，持续 | V8 子进程、MP4 Fuzz、性能分析 | 异常脚本隔离，消毒器与回归语料通过 |

周数仅供排期，按验收条件决定是否进入下一阶段。每个里程碑保留能编译、能测试的中间提交；避免一次性移动全部源文件。优先让核心逻辑可测试，再调整目录结构。
