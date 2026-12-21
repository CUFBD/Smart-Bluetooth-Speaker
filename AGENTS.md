# 小智蓝牙音箱开发约定

适用于全志 T113 / Tina Linux 的 `xiaozhi_bt_ai`。用中文沟通。开始任务时先查看相关目录的规则、当前改动和调用链。若有 `.cobridge/AI_CONTEXT.md`，先阅读历史上下文。文件缺失时以当前源码、构建配置和实测结果为准，说明缺失即可。

## 源码位置

本仓库用于 Smart-Bluetooth-Speaker 的 C++17 重构。先确认当前分支是否已导入源码。下文路径相对于包含 `app/`、`app_ai/`、`app_bt/` 和 `build.sh` 的源码根目录。若当前分支只有文档，请在已有的 `xiaozhi_bt_ai` 工作区验证，并注明验证所用的源码版本。不要仅根据本文创建空目录或声称已在当前分支完成测试。

## 工作方式

- 重构时使用 Ponytail 默认 full 模式。优先复用现有代码、C++17 标准库和 Linux 接口。未安装该技能时遵循本文件中的同等原则。
- 一次迁移一个可独立验证、可回退的行为。先为旧行为留一条可运行的回归检查，再替换实现。避免顺带改界面、调声学参数或升级第三方库。
- 先看 `git status --short` 和 `git remote -v`。共享目录可能没有 Git 元数据，不能据此推断远端。保留用户改动，提交前核对差异，排除密钥、设备配置、原始麦克风录音、日志及临时构建产物。
- 开发记录区分已实现、主机验证、板端验证和待验证。任何性能结论都要记录场景、采样时长和基线。

## 模块边界

| 入口 | 职责 | 修改时要保护的行为 |
| --- | --- | --- |
| `app/main.c`、`app/ui/page_smart_speaker.c` | `demo`，LVGL 主线程渲染 | 1424×280，黑胶中心悬浮球只开关局部对话窗。保留主页和蓝牙播控。无手动唤醒或打断，不引入 Qt。 |
| `app_bt/main.cpp`、`component/bt_audio/` | `app_bt`，A2DP、AVRCP 和音频焦点 | 对话时音乐继续播放并降低音量。最后一条用户指令优先，释放焦点时尊重暂停、切歌和音量变化。 |
| `app_ai/main.c`、`app_ai/xiaozhi/`、`app_ai/kws/` | `app_ai`，采播、唤醒、VAD、对话和网络 | 保留 Hello Computer、语音打断、旧播报尾包处理、超时恢复及断线清理。 |
| `component/ipc/ipc.h` | 三进程 Unix 域数据报协议 | 保持已有消息编号、结构布局和字段语义，保留废弃编号。C 和 C++ 进程要能混跑。 |

## C++17 迁移

1. 从一个模块的资源所有权和状态开始。用 RAII 管理文件描述符、锁、线程及 ALSA 句柄。退出时先通知并唤醒工作线程，等待退出后再销毁其依赖。C 回调边界不得泄漏异常。
2. 每组业务状态由一个执行上下文负责修改。其他线程投递事件，LVGL 对象只在 UI 线程访问。跨线程快照用锁保护，简单独立标志可用原子量。不要用 `volatile` 做线程同步。
3. 简单离散值使用 `enum class`。互斥状态携带不同数据时考虑 `std::variant` 和 `std::visit`。播放、录音、网络可以并行，分别建模。仅在确有共用转换时提取父状态。用会话编号或等效机制隔离迟到的事件。
4. 保持 C ABI 兼容，必要时用 `extern "C"`。不把 STL 对象、指针或进程内地址写入 IPC。不要为单一实现预建抽象层或引入新的状态机依赖。
5. 音频实时路径复用缓冲区，避免逐帧堆分配、阻塞网络调用和高频日志。区分 16 kHz 单声道 10 ms 的 AEC 帧和 60 ms 的 Opus 帧。更改混音参考时核对实际 ALSA 参数、参考失效回退和双讲人声保留。

## 构建与验证

在 Ubuntu 项目根目录执行。先核对 `build.sh` 的工具链路径。首次交叉编译使用 `bash build.sh -t113`。已有 T113 CMake 构建目录时，仅构建受影响的目标，例如 `cmake --build build --target demo -j4`，另两个目标为 `app_ai` 和 `app_bt`。不要混用主机和 ARM 构建缓存。`build.sh -clean` 会删除整个 build 目录。

修改音频同步或焦点时，分别运行对应的 Linux 主机测试。

```sh
set -eu
out=$(mktemp -d)
gcc -std=gnu11 -Wall -Wextra -Werror tools/test_t113_mix_ref.c -o "$out/mix"
"$out/mix"
g++ -std=c++17 -Wall -Wextra tools/lab_ipc.cpp -pthread -o "$out/ipc"
"$out/ipc"
g++ -std=c++17 -Wall -Wextra -ffunction-sections -fdata-sections \
  -Icomponent/ipc -Icomponent/bt_audio tools/repro_bt_focus.cpp \
  -pthread -Wl,--gc-sections,--wrap=open -o "$out/focus"
"$out/focus"
```

- UI 改动检查未连接、长曲名、播放暂停、长字幕滚动、弹窗开关和返回主页。可用 `XZ_CHECK_ORB=1` 启动测试实例，结束后恢复默认启动。事件自测不能代替真人触摸。
- 对话改动参考 `tools/build_duplex_sim.py` 和 `tools/run_duplex_sim.sh`。该测试会切换 AI 进程并上传合成语音。核对打断一次、第二句完整识别和恢复正常进程。合成注入不能证明真实外放下的误打断率。
- 涉及蓝牙、AEC 或 VAD 时补测音乐单放、近远场唤醒、小智播报、用户插话、切歌后暂停和异常退出。记录欠载、重新同步、误触和漏检。未接板时明确列出缺测项。
- 用户要求部署时先用 `adb devices` 核对目标。全量部署使用 `bash push_to_board.sh`，先检查它对系统文件的写入和进程重启。单模块验证优先备份并替换对应的临时程序，避免打断其他进程。`/tmp` 重启后清空。核对运行中可执行文件的哈希、进程和日志，旧版 adbd 的退出码不足以证明成功。
