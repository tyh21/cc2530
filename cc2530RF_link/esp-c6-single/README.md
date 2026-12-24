# esp-c6-single —— 单 ESP32-C6 的 pic_link 网关 + 推图机

一颗 **ESP32-C6** 把原来两台（S3 的 `s3_pusher` + C6 的 `esps3c6-cc2530`）的活全干了：
PC 浏览器经 **USB 串口（默认 UART0 + 板载 CH343，或可选芯片自带 USB Serial/JTAG）**
发 `A5 5A` 帧 → C6 直接组 802.15.4 射频帧 → CC2530 节点（blozi420，地址 0xB420）。
内嵌演示图也能自己推（上电自动推一次 / 控制台 `p`）。

```
  PC 浏览器 tools/image_pusher.html  ──USB-C (Web Serial, 115200)──►  ESP32-C6 (本固件)
                                                                        │ IEEE 802.15.4
                                                                        │ ch20 / PAN 0xCAFE / 短地址 0x1213
                                                                        ▼
                                                                    CC2530 节点 0xB420
```

## 1. 和「S3_C6_NanoAP 双芯片方案」的对应关系

| 之前（esps3c6-cc2530 + s3_pusher） | 现在（esp-c6-single，单 C6） |
|---|---|
| C6：802.15.4 电台 + PL 网关（UART1 收帧 → RF） | 同一套代码 `radio802154.c` / `pl_gateway.c`，输入从 UART1 改成 **板载 USB 串口（默认 UART0 + CH343，可选 USB Serial/JTAG）** |
| S3：`pl_host.c`（START→DATA×157→END 停等）、`img_upload.c`（网页收图） | `pl_host.c` 本地直接调 `pl_gateway_serve_frame()`（不走串口）；网页的帧直接由 C6 网关收 |
| S3：USB 控制台 `p/s/r/h`、`image_data.c` 演示图、`image_pusher.html` | 原样搬过来，提示符 `C6> ` |
| S3：转发 C6 的 UART0 日志([C6] 前缀) | 不需要 —— C6 日志直接打自己的 USB 口 |
| s3_flasher 经 S3 烧 C6 | 不需要 —— `idf.py -p COMx flash` 直连 C6 的 USB |

协议、帧格式、网络参数（ch20、PAN 0xCAFE、网关 0x1213、节点 0xB420）、
以及之前踩过的 3 个坑的修复全部一致（见第 6 节）。

## 2. 目录结构

```
esp-c6-single/
├── CMakeLists.txt              # 顶层 ESP-IDF 工程
├── sdkconfig.defaults          # esp32c6 / 802.15.4 / console=USB Serial/JTAG / PL 默认值
├── .gitignore
├── README.md
├── main/
│   ├── CMakeLists.txt
│   ├── Kconfig.projbuild       # menuconfig: 信道/PAN/地址/节点表/发射功率/自动推图
│   ├── main.c                  # app_main: USB 控制台 + 收图帧分发 + 本地演示图推图
│   ├── pl_proto.h / .c         # pic_link 协议常量、统一图源常量、CRC16-CCITT
│   ├── radio802154.h / .c      # ESP32-C6 802.15.4 电台层（BasicRF 兼容帧 + 等 MAC ACK）
│   ├── pl_gateway.h / .c       # 网关逻辑：START/DATA/END/TIME -> RF（串口帧收、本地推共用）
│   ├── pl_host.h / .c          # 本地推图（pic_push_420.py 的 Gateway.push() 单芯片版）
│   ├── uart_link.h / .c        # 控制台/收图字节通道（默认 UART0 GPIO16/17，可选 USB Serial/JTAG）
│   ├── image_data.h / .c       # 内嵌 400x300 演示位图 PL_DEMO_IMAGE[15000]（自动生成）
└── tools/
    ├── image_pusher.html       # 单文件网页：选图/裁剪/旋转/黑白预览 → Web Serial 推图
    ├── c6_console.py           # 串口控制台（敲 p/s/r/h）
    ├── gen_demo_image.py       # 重新生成演示图 → main/image_data.c/.h
    └── demo_image_preview.png  # 演示图预览
```

## 3. 硬件要求

- **一块带 USB 的 ESP32-C6 开发板**，比如 **ESP32-C6-DevKitC-1**（USB-UART 口接 CH343，
  VID **1A86**、PID **55D3**，COM23 等；也支持板子自带的 USB Serial/JTAG 口，VID **303A**、PID **1001**）。
  - 默认配置走 **UART0：TX=GPIO16、RX=GPIO17**（IDF 默认，正好接 CH343 USB-UART；
    **别把这两个脚写反**，写反会把自己的输出回读成命令造成死循环）。
  - 若板子插的是「USB Serial/JTAG」口：`idf.py menuconfig` 把 `PL_LINK_TRANSPORT` 选成
    `PL_LINK_USBJTAG`，并把 console 改成 `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y`。
  - 网页 `image_pusher.html` 同时过滤 **1A86:55D3** 和 **303A:1001**，两种口都能选。
- Flash：8MB（C6-WROOM-1-N8，和 sdkconfig 一致）。
- **不能用 S3_C6_NanoAP 板上那颗 C6**：那颗 C6 的 USB 没引出（板的 USB-C 只连 S3），
  C6 的 UART0/UART1 也都接在 S3 上。要在 NanoAP 板上单独跑这颗 C6，得飞线它的 USB D+/D-，
  或者自行把 console 改回 UART0 接 USB-TTL。

## 4. 编译 / 烧录

本机 ESP-IDF v6.0.1（`C:\esp\v6.0.1\esp-idf`）实测 `idf.py build` 通过：0 warning，
app `esp_c6_single.bin` ≈ 280 KB（0x44720，分区剩余 73%）。

```bat
cd C:\Users\tyh21\Desktop\cc2530\esp-c6-single
idf.py set-target esp32c6
idf.py build
idf.py -p COMxx flash monitor        :: COMxx = 板子的 USB 串口（CH343 或 USB Serial/JTAG）
```

烧录地址（IDF 默认）：`bootloader.bin @0x0`、`partition-table.bin @0x8000`、`esp_c6_single.bin @0x10000`。
（也可以 `python -m esptool --chip esp32c6 -p COMxx write-flash ...`，等同 `idf.py flash`。）

## 5. 使用

上电后：打印 banner → 2 秒后自动推一次内嵌演示图（可在 menuconfig 关 `PL_AUTO_PUSH`）→ 进命令循环，
提示符 `C6> `。控制台和收图都在**同一个 USB 串口**（115200 8N1）。

### 5.1 网页推图（推荐）

1. Chrome / Edge 打开 `tools/image_pusher.html`（单文件，无需服务器）；
2. 选图片 → 裁剪（4:3 框）/ 旋转 → 400×300 黑白预览（抖动/阈值滑杆）；
3. 「**连接 C6 串口（USB）**」→ 选 ESP32-C6 的串口（CH343 1A86:55D3 或 USB Serial/JTAG 303A:1001）；
   等看到 `C6> ` 提示（页面会自动发 `s` 试探）；
4. 「推图到价签」→ 网页按 START → DATA×157（逐块停等 ACK）→ END 发帧；
   C6 收到直接 802.15.4 推给节点，日志区同步显示 `[GW] ... all MAC-ACK ok`。

### 5.2 串口控制台

```bat
python tools\c6_console.py COMxx
```

| 命令 | 说明 |
|---|---|
| `p` / `push` | 再推一次内嵌演示图（400x300, 15000 B） |
| `s` / `status` | 状态：uptime / 推图次数 / 网络参数 / RF 统计 |
| `r` / `reboot` | 重启 C6 |
| `h` / `help` | 帮助 |

### 5.3 换演示图

```bat
python tools\gen_demo_image.py       :: 改脚本里的文字/图案 -> main/image_data.c/.h
idf.py build flash
```

## 6. 关键参数（2026-12-24 实测稳定）

单 C6 直连推图（本地演示图 / 网页直连）在默认参数下**连续 6 次全部出图**，
这组参数是实测调出来的，默认写死在 `sdkconfig.defaults`：

| 参数 | 默认 | 说明 |
|---|---|---|
| `PL_CHUNK_PACE_MS` | 25 | DATA 块间节拍。节点单线程+单射频缓冲，单 C6 直连没有串口限速，必须放慢 |
| `PL_START_WAIT_MS` | 1500 | START 后等节点擦完 Flash 再回 ACK，避免开头丢块 |
| `PL_DATA_REPEAT` | 2 | 每块 DATA 盲发 2 次（节点有去重位图，重复包安全忽略），补偿单块偶发丢失 |

**调参过程**：最初默认 `pace=12/start_wait=500/repeat=1` 时约一半成功、有时蓝灯黑屏；
把 `start_wait` 调到 1500、`pace` 调到 25、`repeat` 调到 2 后，连续多次稳定出图。
如果现场还出现蓝灯黑屏，优先加大 `repeat`（3）或 `start_wait`（2000）。

运行时也可在控制台临时调（`d <ms>` 节拍、`w <ms>` START 等待、`n <k>` 重复次数、`t <dbm>` 功率），
`s` 看当前值。


串口帧（网页 Web Serial / 控制台二进制帧）：
`A5 5A | LEN_H LEN_L | TYPE | PAYLOAD(LEN) | CRC_H CRC_L`，CRC16-CCITT(0x1021, init 0xFFFF) 覆盖 TYPE+PAYLOAD；
`LEN ≤ 104`。

| TYPE | PAYLOAD | C6 回复 |
|---|---|---|
| `0x01` START | 总长 2B（大端，=15000） | ACK(0xFFFF)，**500ms 后**才回（见下） |
| `0x02` DATA | `SEQ_H SEQ_L LEN DATA.. CRC_H CRC_L`（块 CRC 覆盖 SEQ+LEN+DATA） | ACK(seq)；坏包/序号错 → 不回（SESSION 作废，上位机整图重传） |
| `0x03` END | 空 | ACK(0xFFFF) |
| `0x04` TIME | `Y_H Y_L 月 日 时 分 秒`（7B） | ACK(0xFFFF) |

ACK 帧：`A5 5A 00 02 80 SEQ_H SEQ_L CRC_H CRC_L`。

RF 载荷（C6 → 节点）：`TYPE(0x11 START / 0x12 DATA / 0x13 END) | SEQ_H SEQ_L | LEN | DATA | CRC_H CRC_L`，
外层 802.15.4：FCF `0x8861`（data, AR=1, PAN 压缩, 短地址）, PAN/地址小端, 每帧等节点硬件 MAC ACK，
无 ACK 重发 3 次；**成功/失败判定和日志与 esps3c6-cc2530 相同**。

传输时序（网页端负责）：START 超时 20s、DATA/END 超时 0.5s、每帧重发 3 次、失败整图重传 3 次
（`image_pusher.html` 已实现；本地演示图推图用 `CONFIG_PL_RETRIES` 次整图重试）。

## 7. 改代码 / 排查时别忘的 3 个坑（已在代码里修好，别退回去）

1. **START 后等 500ms**：节点收到 START 要先擦 4 个 4KB Flash 扇区（~200-400ms），期间收不了 DATA；
   所以 `pl_gateway_serve_frame()` 在 START 分支 RF 发完后 `vTaskDelay(500)` 才让调用方回 ACK。
2. **C6 的 802.15.4 帧长度字节要含 2 字节 FCS**：`f[0] = MHR(9) + payload + 2`（硬件自己算 FCS）。
3. **FCS 占位从 `10 + len` 开始**（含长度字节，不是 `9 + len`）：写错会清零 payload 最后一字节
   （协议 CRC 低字节）→ 节点 CRC 失败静默丢包，但硬件 FCS 合法照样回 MAC ACK（最易误判）。

其它：`esp_ieee802154_transmit(..., false)` 不做 CCA（靠停等 + MAC ACK 重发）；`set_promiscuous(false)` + `rx_when_idle`
才会开硬件地址过滤/自动 ACK；短地址 0x1213、PAN 0xCAFE、ch20 必须和节点一致。

## 8. 验证状态（2026-12-24，COM23 单 C6 开发板 + blozi420 节点实测通过）

- ✅ `idf.py build`（ESP-IDF v6.0.1，esp32c6）通过，0 warning，`esp_c6_single.bin` 280 KB。
- ✅ 上电自动推演示图：`I (3707) PLGW: [GW] 0xB420 all MAC-ACK ok`、
  `END ok: 157 chunks, 15000 bytes; stat rx=0 tx_ok=159 tx_fail=0`。
- ✅ 控制台 `s` 正常；`p` 重推演示图正常（`0xB420 all MAC-ACK ok`）。
- ✅ **网页同款 A5 5A 收图协议实测**：START(0xFFFF) → DATA×157 逐块 ACK(seq) → END(0xFFFF) →
  `[GW] 0xB420 all MAC-ACK ok`、`END ok: 157 chunks, 15000 bytes`；上传位图 CRC 0xF5C7，与节点收到一致。
- ✅ 网页（`image_pusher.html`）无头 Chrome 冒烟：选图/裁剪/旋转/抖动预览正常，JS 语法通过。
- 排查记录：UART0 的 TX/RX 必须是 **TX=GPIO16 / RX=GPIO17**（IDF 默认）；写反会把自己的输出回读成命令，
  出现 `未知命令` 无限刷屏。