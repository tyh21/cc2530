# esps3c6-cc2530 — ESP32-C6 802.15.4 电台固件（pic_link / CC2530 网关替代）

方案 A：给 **S3_C6_NanoAP** 板子上的 **ESP32-C6** 写自定义 802.15.4 电台固件，
把原来 `cc2530_RF_link` 里 **CC2530 网关（LG213）的射频转发部分** 搬到 C6 上，
让 ESP32-S3（WiFi/网页/串口主机）能通过 C6 和 CC2530 节点（BasicRF，802.15.4）通信。

```
  PC / ESP32-S3 (主机: WiFi, 网页, 串口)                ESP32-C6 (本固件: 电台 + PL 网关转发)
        │                                                   │
        │ UART1 115200  A5 5A 帧                            │ IEEE 802.15.4
        └── S3 GPIO14 → C6 GPIO2 (RX)  ───────────────────►│ ch20, PAN 0xCAFE, 短地址 0x1213
            S3 GPIO13 ← C6 GPIO3 (TX)  ◄───────────────────│ FCF 0x8861, 硬件 CRC, MAC ACK
                                                           │
                                                           ▼
                                         CC2530 节点（blozi420 0xB420 / LG290 0x1290 / blozi290 0xB290 …）
```

对外协议（**UART 侧**）和 PC ↔ CC2530 网关的那套 `pl_proto.h` **完全一样**：
`pic_push.py` / `pic_push_420.py` 发什么帧，C6 就转发什么帧；C6 回的 ACK 也和 CC2530 网关一模一样。
所以 S3 侧以后只要做「串口直通 / WiFi↔UART 桥」就能直接复用 PC 端工具。

## 1. 和 CC2530（TI BasicRF）对齐的关键点

| 项目 | 值 | 说明 |
|---|---|---|
| PHY | 2.4GHz IEEE 802.15.4, O-QPSK 250 kbps | CC2530 与 ESP32-C6 同一套 PHY |
| 信道 | 20 (2445 MHz) | `CONFIG_PL_CHANNEL` |
| PAN ID | 0xCAFE | `CONFIG_PL_PAN_ID` |
| 本机短地址 | 0x1213（原 CC2530 网关地址） | `CONFIG_PL_ADDR_GATEWAY` |
| 目标节点 | 0xB420（blozi420）；可再加 3 个 | `CONFIG_PL_NODE_ADDR_1..4`，0 = 未用 |
| 802.15.4 FCF | **0x8861**（帧里字节 0x61, 0x88） | data 帧、ACK request=1、PAN ID 压缩、短地址、帧版本 0（和 BasicRF 的 `BASIC_RF_FCF_ACK` 一致） |
| 空口字节序 | 小端（PAN、地址 LSB 在前） | CC2530 上 `UINT16_HTON` 在 little-endian 是空宏，BasicRF 就是小端 |
| 地址字段 | 压缩后只有 1 个 PAN：`PAN | dst short | src short` | src = 0x1213，dst = 节点短地址 |
| 帧长度字节 | C6 填 `9 + payload`（不含 FCS），硬件补 FCS | 与 CC2530 自己写长度字节（含 FCS）在空口上是同一个 PSDU |
| 可靠性 | 依赖 **802.15.4 硬件 MAC ACK**（BasicRF `ackRequest=TRUE`，CC2530 `AUTO_ACK`） | C6 发送后等节点 ACK；无 ACK 重发 3 次（每次 2ms 间隔），语义和原网关 `basicRfSendPacket` 返回 `SUCCESS` 一致 |
| RF 载荷 | `TYPE | SEQ_H SEQ_L | LEN | DATA(LEN) | CRC_H CRC_L` | CRC16-CCITT（poly 0x1021, init 0xFFFF）覆盖 TYPE..DATA，仅协议层用；802.15.4 的 FCS 是硬件另外算的，两层不要混 |
| 节点发送（RX） | 本协议节点**不发数据帧**（只回 MAC ACK） | C6 侧 `receive_done` 只做计数并归还缓冲；若以后有节点发帧也会被接收计数 |

> 相对原 CC2530 网关（`cc2530_LG213/src/pl_gateway.c`）的两处放宽，方便一套固件兼容不同尺寸的图：
> - `START` 的总长不再硬校验等于某个固定值（2756 / 15000 都直接放行，只打日志）；
> - `DATA` 包数不限，直到 `END` 为止（仅校验单包 `LEN <= 96`、`seq` 连续、块 CRC）。
> 原网关把自己那块 LG213 屏也刷了；C6 没屏，这一步去掉。

## 2. 目录结构

```
esps3c6-cc2530/
├── CMakeLists.txt           # 顶层工程（ESP-IDF）
├── sdkconfig.defaults       # esp32c6 / 802.15.4 / PL 网关默认值（8MB flash、1ms tick）
├── README.md
├── s3_flasher/              # S3 侧烧录器（PlatformIO/Arduino，esp-serial-flasher，内嵌本工程 3 个 bin）
├── s3_pusher/               # S3 侧推图主机（ESP-IDF，S3 控制 C6 发图：START/DATA/END）
└── main/
    ├── CMakeLists.txt
    ├── Kconfig.projbuild    # menuconfig: 信道/PAN/地址/UART 引脚/发射功率
    ├── main.c               # app_main: UART → radio → pl_gateway_run()
    ├── pl_proto.h / .c      # pic_link 协议常量 + CRC16-CCITT（从 CC2530 项目移植）
    ├── uart_link.h / .c     # UART1（S3 ↔ C6 协议串口）
    ├── radio802154.h / .c   # esp_ieee802154 初始化 / BasicRF 兼容帧 / MAC ACK 等待
    └── pl_gateway.h / .c    # START/DATA/END/TIME 停等转发状态机（pl_gateway.c 移植）
```

## 3. 编译（本机已实测通过）

环境：ESP-IDF **v6.0.1**（`C:\esp\v6.0.1\esp-idf`，工具在 `C:\Espressif`，目标 esp32c6 已安装 riscv32-esp-elf 工具链）。

用 Espressif 的「ESP-IDF 6.0 CMD」/ PowerShell（已 export 环境）执行：

```bat
cd C:\Users\tyh21\Desktop\cc2530\esps3c6-cc2530
idf.py build
```

`sdkconfig.defaults` 里已经写了 `CONFIG_IDF_TARGET="esp32c6"`，不需要先 `set-target`；
要改参数用 `idf.py menuconfig` → **pic_link 802.15.4 gateway (ESP32-C6)**。

产物（`build/`）：

| 文件 | 烧录地址 | 说明 |
|---|---|---|
| `build/bootloader/bootloader.bin` | `0x0` | IDF 6.0.1 生成的 C6 bootloader |
| `build/partition_table/partition-table.bin` | `0x8000` | 分区表（app 1MB） |
| `build/esps3c6_cc2530.bin` | `0x10000` | 本固件 app（~266 KB） |

> 如果不在已 export 环境的终端里，可参照 `export.bat` / `export.ps1`，或在 bash 里手动设置
> `IDF_PATH=C:/esp/v6.0.1/esp-idf`、`IDF_TOOLS_PATH=C:/Espressif`、`IDF_PYTHON_ENV_PATH=C:/Espressif/python_env/idf6.0_py3.12_env`、
> `ESP_ROM_ELF_DIR=C:/Espressif/tools/esp-rom-elfs/20241011/` 并把 `riscv32-esp-elf`、`cmake 4.0.3`、`ninja 1.12.1` 加进 PATH。

## 4. 烧录到 NanoAP 的 ESP32-C6

**注意：NanoAP 板的 USB-C 只连 ESP32-S3，C6 没有直连 USB。** 所以不能直接 `idf.py -p COMx flash` 给 C6 烧。三条路：

> 其中「S3 上跑 esp-serial-flasher」的现成工程就在 [`s3_flasher/`](s3_flasher/README.md)（见 4.4）。

### 4.4 在 S3 上跑 esp-serial-flasher 给 C6 烧（`s3_flasher/` 工程）

**实测通过（2026-12-23，COM24）。** 步骤：先把 C6 固件重新打包成 C 数组（重编过 C6 才需要）→
给 S3 烧 `s3_flasher` 烧录器 → S3 上电后自动通过板内串口把 C6 拉进 ROM 下载模式并烧录。

```bat
:: 0)（可选）重编过 C6 固件才需要：把 ../build 的 3 个 bin 重新打成 C 数组
cd C:\Users\tyh21\Desktop\cc2530\esps3c6-cc2530\s3_flasher
python tools\gen_flash_header.py

:: 1) 确认板子在线（USB-C 直连 S3，应显示 VID:PID=303A:1001）
pio device list

:: 2) 把烧录器固件 s3_flasher 写进 S3（COM 口按实际，此处为 COM24）
pio run -t upload --upload-port COM24

:: 3) 看日志：S3 复位启动后自动烧 C6，完成后持续转发 C6 的 UART0 日志
pio device monitor -p COM24 -b 115200
```

**烧录成功的日志（COM24 上应看到）：**

```
[C6] partition-table.bin  verified
[C6] flashing esps3c6_cc2530.bin   @ 0x10000  (266400 bytes)
[C6] esps3c6_cc2530.bin   verified
[C6] >>> C6 flash OK <<<
[C6] now: C6 802.15.4 radio FW (esps3c6-cc2530) is running
ESP-ROM:esp32c6-20220919
I (23) boot: ESP-IDF v6.0.1 2nd stage bootloader
I (24) boot: chip revision: v0.2
I (27) boot.esp32c6: SPI Flash Size : 8MB
... cpu_start: GPIO 17 and 16 are used as console UART I/O pins （C6 日志转发正常）
```

**引脚（S3 侧，NanoAP）：** UART2 TX=**GPIO11** → C6 GPIO17(RX)、RX=**GPIO12** ← C6 GPIO16(TX)、
C6 EN=**GPIO47**、C6 BOOT(GPIO9)=**GPIO21**；`BOOT_HOLD=50ms`、`RESET_HOLD=100ms`、`MD5_ENABLED=1`。
详细配置/时序/排查见 `s3_flasher/README.md`。

> 烧完 `s3_flasher` 后 S3 就不再是 OEPL AP 了；要重烧 C6，给 S3 断电再上电即可，它会自动再烧一遍。

### 4.1 先用 PC（或 USB-TTL）单独验证 C6 固件（推荐先做）

不经过 S3，用 USB-TTL 直接接 C6 的协议串口：

| USB-TTL | C6 引脚 |
|---|---|
| RX | **GPIO3**（C6 UART1 TX） |
| TX | **GPIO2**（C6 UART1 RX） |
| GND | GND |

然后（需要 C6 已被烧好本固件，烧写见 4.2 / 4.3）：

```bat
cd C:\Users\tyh21\Desktop\cc2530\cc2530_RF_link
python pic_push_420.py 图片.png COMx 115200
```

- 节点（blozi420，地址 0xB420，信道 20，PAN 0xCAFE）收到 START/DATA/END 后应正常刷图；
- C6 的日志在 **UART0（GPIO16=TX, GPIO17=RX, 115200）**，可以再接一路 USB-TTL 看 `ESP_LOG`
  （`RF: 802.15.4 ready ...`、`PLGW: [GW] START ...`、`[GW] 0xB420 all MAC-ACK ok` 等）。
- NanoAP 板上 C6 的 UART0（GPIO16/17）本来就接到 S3 的 GPIO11/12（调试串口），如果 S3 上跑的是
  OEPL 固件，日志会从 S3 的 USB 串口（COM24）吐出来。

### 4.2 用现成的 OEPL S3 固件（板上原厂）网页/OTA 给 C6 刷自定义固件

板上 S3 现在是 OpenEPaperLink 3.x 固件，它带 `POST /update_c6?url=<目录>/` 接口（见 `S3_C6_NanoAP by ATC1441/FLASHING.md`）。
做法：把下面三个文件 + 一个 `firmware_C6.json` 清单放进同一个 HTTP 目录（要支持 HTTP/1.1 长连接，别用 `python -m http.server`）：

- 清单里的文件名对应：bootloader → `build/bootloader/bootloader.bin`（地址 `0x0`）、
  partition-table → `build/partition_table/partition-table.bin`（`0x8000`）、
  app → `build/esps3c6_cc2530.bin`（`0x10000`）；
- 清单格式直接照 3.01 发布里的 `firmware_C6.json` 抄，只改这三个文件名/大小/版本号即可；
- 触发：`curl -X POST "http://<AP_IP>/update_c6?url=http://<PC_IP>:<PORT>/"`（末尾 `/` 不能少；Windows 防火墙放行该 Python）。

### 4.3 外部 USB-TTL 直接给 C6 走 UART0 下载

C6 的 UART0 是 GPIO16(TX)/GPIO17(RX)（板上已接到 S3 的调试口，可能要先断开/飞线），
外加一个 USB-TTL：交叉接（USB-TTL 的 RX ← C6 GPIO16，USB-TTL 的 TX → C6 GPIO17），GND 共地。
进下载模式：`GPIO9`（C6 BOOT）拉低，同时复位（`EN`/断电重上电；板上 C6 的 EN 由 S3 GPIO47 控制），
然后：

```bat
cd C:\Users\tyh21\Desktop\cc2530\esps3c6-cc2530
python -m esptool --chip esp32c6 -p COMx -b 460800 ^
  write-flash 0x0 build\bootloader\bootloader.bin ^
              0x8000 build\partition_table\partition-table.bin ^
              0x10000 build\esps3c6_cc2530.bin
```

（也可以用 ATC1441 / OEPL 的 ESP32_S3_to_C6_Flasher 在 S3 上直接把这三个 bin 烧进 C6。）

## 5. menuconfig 参数（`pic_link 802.15.4 gateway (ESP32-C6)`）

| 选项 | 默认 | 说明 |
|---|---|---|
| `PL_CHANNEL` | 20 | 802.15.4 信道（11–26） |
| `PL_PAN_ID` | 0xCAFE | BasicRF `rf.panId` |
| `PL_ADDR_GATEWAY` | 0x1213 | 本机（C6）短地址，等于原 CC2530 网关地址 |
| `PL_NODE_ADDR_1` | 0xB420 | 目标节点 1（当前「只发 420」）；换成 0xB290/0x1290 即可发别的节点 |
| `PL_NODE_ADDR_2..4` | 0 | 额外节点（0 = 未用）；填了就一帧发多个节点，各自要 MAC ACK |
| `PL_UART_BAUD` | 115200 | S3 ↔ C6 协议串口波特率 |
| `PL_UART_TX_GPIO` | 3 | C6 → S3（S3 GPIO13） |
| `PL_UART_RX_GPIO` | 2 | S3 → C6（S3 GPIO14） |
| `PL_TX_POWER_DBM` | 0 | 802.15.4 发射功率 |

## 6. 排查要点

> **已实测打通（2026-12-24）**：S3(`s3_pusher`) → C6(`esps3c6-cc2530`) → 802.15.4 →
> `cc2530_blozi420` 节点，157 块全 ACK、节点 LED 亮、演示图正常刷出。
> 途中踩过三个坑，都已在代码里修好，改代码时别再退回去：
>
> 1. **START 后必须等节点擦 Flash**：`cc2530_blozi420` 节点收到 START 会擦 4 个 4KB 扇区（~200-400ms），
>    期间射频收不到数据；C6 网关在回 UART ACK 前 `vTaskDelay(500ms)`，对应原
>    `cc2530_LG213_only420/src/pl_gateway.c` 的 `gw_delay_ms(500)`。
> 2. **ESP32-C6 的 802.15.4 帧长度字节要含 2 字节 FCS**：`f[0] = MHR + payload + 2`，
>    否则硬件把 payload 末 2 字节当 FCS，节点 `n != 6+len` 整包丢弃。
> 3. **FCS 占位从 `10 + len` 开始**（不是 `9 + len`）：帧布局是
>    `[0]=len [1..9]=MHR [10..9+len]=payload [10+len..11+len]=FCS`，
>    写错会把 payload 最后一个字节（协议 CRC 低字节）清零 → 节点 CRC 校验失败 → 静默丢包，
>    但硬件 FCS 合法所以仍回 MAC ACK（最容易迷惑人的一个坑）。

- **全 TX FAIL / `no MAC ACK`**：核对信道（节点侧 `PL_CHANNEL=20`）、PAN（0xCAFE）、节点短地址；
  确认节点已上电（CC2530 的 `AUTO_ACK` 是硬件行为，节点只要在接收就能回 ACK）；确认天线在 C6 模组上。
- **UART 收不到帧**：确认 S3（或 USB-TTL）与 C6 的 TX/RX 是交叉接、115200 8N1；
  NanoAP 板内协议串口是 S3 GPIO14→C6 GPIO2、C6 GPIO3→S3 GPIO13（引脚可在 menuconfig 改）。
- **C6 的 802.15.4 和 WiFi 不能同时开**：所以 NanoAP 用 S3 跑 WiFi、C6 专心当电台——本工程就是后者。
- 本固件**不做 CCA**（`esp_ieee802154_transmit(frame, false)`），靠停等 + MAC ACK 重发保证；
  如果现场 2.4GHz 干扰大，可以把 `radio802154.c` 里该参数改成 `true`。
- 原 CC2530 网关在 DATA 之后会回 ACK，PC/S3 拿到 ACK 才发下一帧——C6 的行为完全相同（`PL_U_ACK 0x80`）。
- **ESP-IDF 6.0.1 的 ACK 超时是固定 200 ms**（`esp_ieee802154_dev.c`）：节点不在线时每帧要等满 200ms×3 次重发，
  157 包会拖到 ~90s 才报错，这是正常现象；节点在线时 ACK 约 1ms 内回来，不受影响。

## 7. S3 侧推图程序（`s3_pusher/`，已写好并上板跑通 UART 段）

C6 固件只做「UART(PL 帧) ↔ 802.15.4 转发」；**S3 侧跑 `s3_pusher/`**，就是原来 PC 上
`pic_push_420.py` 干的事：内嵌 400x300 演示图，通过 UART1 给 C6 发 START → DATA×157 → END（停等 ACK）。

```bat
:: 编译 + 烧 S3（先把 s3_pusher 写进 S3；会覆盖之前的 s3_flasher）
cd C:\Users\tyh21\Desktop\cc2530\esps3c6-cc2530\s3_pusher
idf.py set-target esp32s3
idf.py -p COM24 flash monitor
```

上电 2 秒后自动推一次演示图；之后在 USB 控制台（COM 口）输入：
`p`/`push` 再推一次，`s`/`status` 状态，`h`/`help` 帮助。
C6 的日志（UART0 → S3 GPIO12/11）会以 `[C6]` 前缀打到控制台。

**网页推图**：`s3_pusher/tools/image_pusher.html`（单文件）——用 Chrome/Edge 打开，
选图 → 剪裁（4:3 框）/旋转 → 400×300 黑白预览 → 「连接 S3 串口」(Web Serial) → 「推图到价签」。
它把位图用同一套 A5 5A 帧（START/DATA×157/END）通过 USB 串口发给 S3，S3 再经 C6 推给节点；
固件新增 `main/img_upload.c` 负责 USB 收图（详见 `s3_pusher/README.md` 第 8、9 节）。

实测（2026-12-24，整条链路打通）：

```
[S3] 推图 #1: 演示图 400x300, 15000 字节
[1/3] START: 总长 15000 字节, 157 块 x 96B (末块 24B)
[C6] [GW] START total=15000
[3/3] RF 转发: 1/157 … 157/157 块
[S3] 完成! 节点开始刷屏 (blozi420 全刷 ~3s)
[C6] [GW] 0xB420 all MAC-ACK ok
[C6] [GW] END ok: 157 chunks, 15000 bytes; stat rx=0 tx_ok=318 tx_fail=0
```

节点侧：红灯亮（收数据）→ 绿灯亮（刷屏）→ 400x300 演示图正常显示。
对照实验：`cc2530_LG213_only420` 网关 + `pic_push_420.py` 推同一节点也正常，两边协议一致。
细节见 `s3_pusher/README.md`。

> 两个别忘了的事：
> 1. 烧了 `s3_pusher` 后 S3 就不再是烧录器（要再烧 C6 就重烧 `s3_flasher`）；
> 2. PC 没开着串口时 USB-Serial-JTAG 输出会丢（TX 环 2048B 满后丢后续，任务照常跑），
>    所以先开 monitor 再触发推图。

备注：C6 即使 RF 没送到也会回 UART ACK（和原 CC2530 网关行为一致，`pl_gateway.c` 照搬），
所以 S3 的「完成!」只代表 UART 这一路通了；节点有没有收到看 C6 的 `[C6]` 日志 / 节点屏幕。