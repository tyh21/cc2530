# s3_pusher —— ESP32-S3 控制 ESP32-C6 推图（pic_link 上位机固件）

方案 A 的 **S3 端**：S3 扮演原来 PC 上 `pic_push_420.py` 的角色，通过板内 UART1 给 C6 发
`A5 5A` 帧（START → DATA×157 → END 停等 ACK），C6（`esps3c6-cc2530` 自定义 802.15.4 电台固件）
再把这些帧通过 802.15.4 发给 CC2530 节点（blozi420，地址 `0xB420`）。

```
  PC ──USB-C── ESP32-S3 (本固件 s3_pusher) ──UART1 115200── ESP32-C6 (esps3c6-cc2530) ──802.15.4── CC2530 节点 0xB420
                   │  USB Serial/JTAG 控制台 (COM 口)        │ UART0 日志 → S3 调试串口 → 控制台 [C6] 前缀
```

## 1. 复用了 `cc2530_RF_link` 的什么

| 本工程文件 | 来自 `cc2530_RF_link` | 说明 |
|---|---|---|
| `main/pl_proto.h/.c` | `cc2530_blozi420/src/pl_proto.h` + `pl_crc16` | 协议常量、CRC16-CCITT（同一套名字/取值） |
| `main/pl_host.c/.h` | `pic_push_420.py` 的 `Gateway` 类 | 用 C 重写的推图主机：`_read_frame` / `send_wait` / `push` 一一对应 |
| `main/uart_link.c/.h` | 同 C6 工程的 `uart_link.c/.h`（函数名一致） | S3<->C6 的 UART1 |
| `main/image_data.c/.h` | `pic_push_420.py` 的 `image_to_bits()` 格式 | 内嵌 400x300 演示图（15000B，bit=1 黑，行优先 MSB first） |

- 协议和 `pic_push_420.py` 完全一致：UART 帧 `A5 5A | LEN_H LEN_L | TYPE | PAYLOAD | CRC_H CRC_L`，
  CRC16-CCITT(poly 0x1021, init 0xFFFF) 覆盖 TYPE+PAYLOAD；START 超时 20s，DATA/END 超时 0.5s，每帧重发 3 次，失败整图重传。
- 相对 `cc2530_RF_link` 的节点/网关代码（IAR 8051）只是换平台：这里用 ESP-IDF/xtensa。

## 2. 文件结构

```
s3_pusher/
├── CMakeLists.txt            # 顶层（ESP-IDF）
├── sdkconfig.defaults        # esp32s3 / 16MB flash / USB Serial-JTAG 控制台 / PL 参数
├── README.md
├── main/
│   ├── CMakeLists.txt
│   ├── Kconfig.projbuild     # menuconfig: UART 引脚/波特率、超时、日志转发、自动推图
│   ├── main.c                # app_main: USB 控制台 + 自动推图 + 命令循环 + C6 日志转发
│   ├── pl_proto.h / .c       # pic_link 协议常量 + CRC16（从 cc2530_blozi420 移植）
│   ├── pl_host.h / .c        # 推图主机: START -> DATA xN -> END（pic_push_420.py 的 C 版）
│   ├── img_upload.h / .c     # USB 串口收图（Web Serial 发来的 A5 5A 帧）-> 调 pl_host 推图
│   ├── uart_link.h / .c      # S3<->C6 协议串口 UART1（TX=GPIO14, RX=GPIO13）
│   └── image_data.h / .c     # 400x300 演示位图 PL_DEMO_IMAGE[15000]（自动生成）
└── tools/
    ├── image_pusher.html     # 单文件网页推图：选图/裁剪/旋转/黑白预览/Web Serial 推图
    ├── s3_console.py         # 串口控制台（敲 p/s/r/h 命令）
    └── gen_demo_image.py     # 重新生成演示图（需要 Pillow + Windows 字体）
```

## 3. 编译 / 烧录

```bat
cd C:\Users\tyh21\Desktop\cc2530\esps3c6-cc2530\s3_pusher

:: 需要 ESP-IDF 6.0.1 环境（和 esps3c6-cc2530 一样的 export 环境）
set IDF_PATH=C:\esp\v6.0.1\esp-idf
idf.py set-target esp32s3
idf.py -p COM24 flash monitor
```

> 烧 `s3_pusher` 会把之前 S3 上的 `s3_flasher` 覆盖掉（S3 不再当烧录器）。
> 以后要再给 C6 烧固件：回到 `s3_flasher` 工程 `pio run -t upload --upload-port COM24` 重新烧即可。

## 4. 运行 / 交互

上电后：打印 banner →（2 秒后）自动推一次演示图 → 进入命令循环，控制台在 USB-C 的 COM 口（115200）。

```
S3> p          # 再推一次演示图
S3> s / status # 状态（uptime / push 次数）
S3> h / help   # 帮助
```

输出（节选，2026-12-24 整条链路打通后）：

```
[S3] 推图 #1: 演示图 400x300, 15000 字节
[1/3] START: 总长 15000 字节, 157 块 x 96B (末块 24B)
[C6] I (...) PLGW: [GW] START total=15000
[3/3] RF 转发: 1/157 块 ... 157/157 块
[S3] 完成! 节点开始刷屏 (blozi420 全刷 ~3s)
[C6] I (...) PLGW: [GW] 0xB420 all MAC-ACK ok
[C6] I (...) PLGW: [GW] END ok: 157 chunks, 15000 bytes; stat rx=0 tx_ok=318 tx_fail=0
```

`[C6]` 前缀的行是 S3 把 C6 的 UART0 日志（S3 GPIO12/11 ↔ C6 GPIO16/17）转发过来的。
S3 上电会先硬件复位 C6（GPIO47=EN、GPIO21=BOOT 置高），再自动推图。控制台还支持 `r / reset`。

## 5. 硬件引脚（NanoAP 板内）

| 用途 | S3 | C6 |
|---|---|---|
| 协议串口 UART1：S3 TX → C6 RX | GPIO14 | GPIO2（UART1 RX） |
| 协议串口 UART1：S3 RX ← C6 TX | GPIO13 | GPIO3（UART1 TX） |
| C6 日志 UART0：C6 TX → S3 RX | GPIO12（UART2 RX） | GPIO16（UART0 TX） |
| C6 日志 UART0：C6 RX ← S3 TX | GPIO11（UART2 TX） | GPIO17（UART0 RX） |

Kconfig 可改（`idf.py menuconfig` → `pic_link S3 image pusher (ESP32-S3)`）：
`PL_UART_BAUD`(115200)、`PL_UART_TX_GPIO`(14)、`PL_UART_RX_GPIO`(13)、
`PL_RETRIES`(3)、`PL_ACK_TIMEOUT_MS`(500)、`PL_START_TIMEOUT_MS`(20000)、
`PL_C6_LOG_FORWARD`(y)、`PL_LOG_UART_TX_GPIO`(11)、`PL_LOG_UART_RX_GPIO`(12)、`PL_AUTO_PUSH`(y)。

## 6. 实测记录（2026-12-24，COM24）

- `idf.py build` 通过（esp32s3，0 warning，app 208 KB）。
- S3 → C6 → 802.15.4 → `cc2530_blozi420` 节点**整条链路打通**：
  157 块全 MAC ACK，`END ok: 157 chunks, 15000 bytes; stat rx=0 tx_ok=318 tx_fail=0`；
  节点红灯亮（收图）、绿灯亮（刷屏），400x300 演示图正常显示。
- 与 `cc2530_LG213_only420` 网关 + `pic_push_420.py` 推同一节点的对照实验一致。
- 排查过程中修掉的 C6 侧三个坑（详见顶层 README 第 6 节）：
  ① START 后等 500ms 让节点擦 Flash；② 帧长度字节含 2 字节 FCS；③ FCS 占位从 `10+len` 开始，
  不能覆盖 payload 末字节（否则节点 CRC 失败但照样回 MAC ACK，最易误判）。

## 7. 两个注意点

- **PC 没在串口上时输出会丢**：USB-Serial-JTAG 控制台的 TX 环缓冲只有 2048 B，
  PC 没读时缓冲区满后会丢后续输出（任务照常执行，不是卡死）。所以要先开 `idf.py monitor`
  或串口工具，再触发推图（或用 `p` 命令重推）。
- **演示图怎么换**：改 `tools/gen_demo_image.py` 后跑 `python tools/gen_demo_image.py` 重新生成
  `main/image_data.c/.h`（400x300，15000B，bit=1 黑，行优先 MSB first——与 `pic_push_420.py` 同格式）。

## 8. 串口控制台怎么启动

控制台走芯片自带的 **USB Serial/JTAG**（USB-C 直连电脑，115200 8N1，如 COM24）。

```bat
:: ① 最方便：工程里的小脚本（连上即可敲命令）
cd C:\Users\tyh21\Desktop\cc2530\esps3c6-cc2530\s3_pusher
python tools\s3_console.py COM24

:: ② 或 ESP-IDF monitor
idf.py -p COM24 monitor

:: ③ 或 PlatformIO monitor
pio device monitor -p COM24 -b 115200
```

- 打开串口时 USB-C 的 DTR/RTS 可能让 S3 复位一次：会先硬件复位 C6、2 秒后自动推一次演示图，
  然后才出现 `S3> ` 提示符。
- 控制台命令：`p` 再推演示图，`s` 状态，`r` 硬件复位 C6 再推，`h` 帮助。
- C6 的日志以 `[C6]` 前缀一起打在这个控制台上。

## 9. 网页推图：`tools/image_pusher.html`（单文件，选图/裁剪/旋转/推图）

用电脑版 **Chrome / Edge** 双击打开 `tools/image_pusher.html`（file:// 即可，网页用 **Web Serial** 直接连 S3 的 USB 串口）。

1. **选图片**：点「选择文件」或把图片拖进虚线框；
2. **裁剪 / 旋转**：编辑画布上有个 4:3 的裁剪框（拖动框内移动、拖四角缩放），
   上方按钮可 90°/180° 旋转；旋转后裁剪框自动重置为居中最大 4:3 框；
3. **黑白处理**：右上是 400×300 黑白预览（Floyd–Steinberg 抖动 / 固定阈值，另有阈值、对比度、亮度滑杆），
   下方显示整图 CRC 与黑像素数，还可「下载 .bin（15000 字节位图）」；
4. **连接串口**：点「连接 S3 串口」，在弹窗里选 **USB 串行设备（VID 303A:1001 = ESP32-S3）**；
   等出现「已连接 ✔」；
5. **推图到价签**：点「推图到价签」，进度条走完 157 块 + END 后，S3 会经 C6 用 802.15.4 推给节点，
   节点刷屏约 3 秒。下方日志区会同步显示 S3 的 `[C6]` 日志（`all MAC-ACK ok` / `END ok`）。

### 网页推图用的协议（S3 固件新增的 USB 收图通道，`main/img_upload.c`）

和 `pic_push_420.py` 的 A5 5A 帧**完全相同**：
`A5 5A | LEN16 | TYPE | PAYLOAD | CRC16(TYPE+PAYLOAD)`

| TYPE | PAYLOAD | S3 回复 |
|---|---|---|
| `0x01` START | 总长 2B 大端（15000） | ACK(0xFFFF) |
| `0x02` DATA | `SEQ_H SEQ_L LEN DATA.. CRC_H CRC_L`（块 CRC 覆盖 SEQ+LEN+DATA） | ACK(seq) |
| `0x03` END | 空 | ACK(0xFFFF)，然后 S3 调 `pl_push_image_retry()` 推图 |

S3 回：`A5 5A 00 02 80 SEQ_H SEQ_L CRC_H CRC_L`（ACK=0x80 / NAK=0x81，CRC 覆盖 TYPE+SEQ2）。
S3 主循环里读到 `0xA5 0x5A` 就进 `img_upload_handle_frame()`，否则照旧按文本行命令（p/s/r/h）处理。

> 实测（2026-12-24，COM24）：用与网页等价的 Python 脚本走同一协议，START/DATA×157/END 全 ACK，
> `[S3] 完成!`，`[GW] 0xB420 all MAC-ACK ok` / `END ok: 157 chunks`；无头 Chrome 里也验证了选图 +
> 裁剪 + 旋转 + 位图生成（CRC 与 Python 的 crc16/frame 构造逐字节一致）。
