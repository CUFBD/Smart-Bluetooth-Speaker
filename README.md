# Smart-Bluetooth-Speaker

全志 T113 / Tina Linux 智能蓝牙音箱。原始应用基线用标签 `baseline-c` 标记。UI、蓝牙、AI 主流程采用 C，已有的 KWS 和音频算法封装使用 C++。

| 目标 | 源码 | 功能 |
| --- | --- | --- |
| demo | app/ | LVGL 1424×280 黑胶播放器、悬浮球对话窗 |
| app_bt | app_bt/、component/bt_audio/ | 蓝牙音乐、AVRCP、音量和焦点 |
| app_ai | app_ai/ | Hello Computer 唤醒、WebRTC AEC/VAD、Opus、小智语音对话和语音打断 |

## 在 Ubuntu 上构建

仓库保留应用源码、板级适配、资源、现用模型和 WebRTC APM 源码。首次构建需从原工程或配套 SDK 补齐以下本地依赖。可用 `sha256sum -c dependencies.sha256` 核对版本。

- `lvgl/` 使用原工程的 LVGL 8.3.1，包含定制 CMakeLists.txt、src 和 demos。仓库只保留 platform 下的显示、触摸驱动和 lv_conf.h。
- `platform/t113/lib/` 与 `component/bt_audio/lib/` 使用匹配的 ARM hard-float SDK 库及蓝牙工具。模拟器另需 platform/x86linux/lib。
- 检查 build.sh、push_to_board.sh、external_libs/webrtc_apm/t113.cross 和 tools/build_t113_apm_neon.sh 中的工具链路径。安装 Meson、Ninja、CMake，使用 Tina GCC 8.3 工具链。

```sh
bash tools/build_t113_apm_neon.sh
bash build.sh -t113
```

板端 Wi-Fi 通过设置页配置。预设热点、天气服务密钥和设备私有配置已移除。天气功能需要自行提供编译宏 WEATHER_KEY。不要提交凭据。运行 `bash push_to_board.sh` 前先检查 adb 设备及脚本中的系统文件写入。应用和模型位于 /tmp，重启后需重新部署。

主机测试见 [AGENTS.md](AGENTS.md)。音频基准测试所用的个人录音不随仓库分发。合成语音打断回归只验证对话链路，远场唤醒和真实双讲仍需实测。
