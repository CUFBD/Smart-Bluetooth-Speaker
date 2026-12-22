# T113 音箱性能基线

应用版本为 4f70261，Tina Linux，双核，采样期间 CPU 频率读数为 720 MHz。启动位置为 /tmp/xiaozhi-test。板端 AI 程序 SHA-256 为 503f862543ae11a2a51abb50ca5a1e268575e78600aaa215d14b67748be5887f。

## 待机与合成对话

| 指标 | 待机 | 合成全双工 |
|---|---:|---:|
| 有效区间数 / 合计时长 | 20 / 23.08 秒 | 20 / 23.10 秒 |
| 整机 CPU 平均 / 区间峰值 | 15.20% / 16.88% | 31.79% / 77.54% |
| AI CPU 平均 / 区间峰值 | 6.52% / 7.11% | 14.72% / 31.31% |
| LVGL CPU 平均 / 区间峰值 | 1.60% / 1.79% | 7.73% / 36.86% |
| AI RSS 峰值 | 8060 KiB | 8744 KiB |
| MemAvailable 最低值 | 49960 KiB | 49520 KiB |
| 温度采样最高值 | 48.7 °C | 68.3 °C |

[待机数据](idle.csv)和[合成对话数据](duplex.csv)保留了进程切换区间。统计时分别选取 app_ai_pct 或 duplex_sim_pct 非空的行，按区间取算术平均。CPU 以双核合计为 100%，整机使用 /proc/stat 前八项增量，扣除 idle 和 iowait。包含采样脚本和系统服务开销。RSS 以 4 KiB 页换算，共享页会重复计入，不可直接相加。未提供 smaps，未测 PSS。

测试时蓝牙无音乐推流。合成语音替换麦克风输入，期间以 duplex_sim 替换 app_ai 并暂停守护。云端识别两句、打断一次并返回第二次播报。短样本无法证明无泄漏、持续满载温度或真实外放下的唤醒率。

## 启动与存储

Wi-Fi 已连接，先 stop-ai，再从调用 start-ai 计时。每约 100 ms 检查音频采集和 MCP 握手日志，/proc/uptime 依次为 2982.14、2983.45、2984.06 秒。一次热启动的采集就绪耗时 1.31 秒，云端握手耗时 1.92 秒。未测整机冷启动。

- Linux 可见内存 110244 KiB。/tmp 为 tmpfs，初始占用 13744 KiB，其中旧应用及脚本备份约 7.5 MiB。清理前保留可回滚版本。
- /mnt/UDISK 容量 70392 KiB，可用 2592 KiB。根目录 overlay 与其共享空间。/rom 为只读镜像，不重复计入。
- overlay/upper/usr/lib 下按 inode 去重再按 SHA-256 分组，共发现 24 份内容重复的独立动态库，重复逻辑大小 7633792 字节。优先在 BSP 打包阶段保留真实版本文件和 SONAME 链接，验证全部依赖后再测可用空间。禁止按文件名推断等价，例如 libcrypto.so 与 libcrypto.so.1.1 大小不同。
- overlay/upper/usr/res 占 33244 KiB。earth01.gif 与 earth02.gif 共 8628 KiB，旧主页和休眠页面仍引用后者。先核对页面可达性与字体注册，再做资源白名单。未删除板端文件或修改分区。
- 对话时 UI 区间峰值明显上升，后续可测字幕滚动、刷新面积与帧率，定位前不归因于单个控件。

## 复测

在主机执行，替换设备序列号。每个区间含 1 秒休眠及采样开销，实际时长以 interval_s 为准。对话采样需另行启动已有的合成语音测试，该测试会向云端发送合成音频。

~~~sh
python3 -B tools/test_t113_perf.py
python3 -B tools/t113_perf.py build/idle.csv --serial 20080411 --seconds 20
python3 -B tools/t113_perf.py build/duplex.csv --serial 20080411 --seconds 44
~~~
