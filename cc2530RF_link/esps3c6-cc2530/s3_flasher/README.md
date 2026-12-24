# s3_flasher —— 在 S3_C6_NanoAP 的 ESP32-S3 上，用 esp-serial-flasher 烧 ESP32-C6

把 `esps3c6-cc2530`（C6 自定义 802.15.4 电台固件）的 3 个 bin 内嵌进 S3 的固件里，
S3 上电 → 通过板内「调试串口 + EN + BOOT」把 C6 拉进 ROM 下载模式 → 逐文件 erase/write/MD5 校验
→ 复位 C6 运行新固件 → 顺带把 C6 的 UART0 日志转发到 S3 的 USB-CDC（COM 口）。

> 底层用的就是 OpenEPaperLink 官方 `ESP32_S3_C6_NANO_AP` 固件同一份 `esp-serial-flasher`
> （`lib/esp-serial-flasher` 从 `OpenEPaperLink/ESP32_AP-Flasher/lib/esp-serial-flasher` 拷来）
> 和同一套引脚/时序配置。

## 1. S3 ↔ C6 烧录用引脚（NanoAP，ATC1441 版）

| 功能 | S3 侧 | C6 侧 | 说明 |
|---|---|---|---|
| 烧录/调试 UART：S3 TX | **GPIO11** | GPIO17 (C6 UART0 RX) | `FLASHER_DEBUG_RXD`（OEPL 的命名） |
| 烧录/调试 UART：S3 RX | **GPIO12** | GPIO16 (C6 UART0 TX) | `FLASHER_DEBUG_TXD`（OEPL 的命名，指 C6 的 TXD） |
| C6 复位 | **GPIO47** | EN | `FLASHER_AP_RESET`，拉低 100 ms 复位 |
| C6 进下载模式 | **GPIO21** | GPIO9 (BOOT) | `FLASHER_DEBUG_PROG`，复位前拉低、保持 50 ms |

> 注意方向：**S3 的 TX 是 GPIO11、RX 是 GPIO12**（和 OpenEPaperLink 的
> `Serial2.begin(115200, SERIAL_8N1, FLASHER_DEBUG_TXD=12, FLASHER_DEBUG_RXD=11)` 一致：
> Arduino 的 `begin(..., rxPin, txPin)` 里第 3 个参数是 RX 脚）。
> 协议串口（C6 GPIO2/3 ↔ S3 GPIO13/14）**不能**用来烧录，烧录只走 UART0。

## 2. esp-serial-flasher 配置（= platformio.ini 的 build_flags + main.cpp 的 config）

```ini
; platformio.ini  build_flags（和 OEPL [env:ESP32_S3_C6_NANO_AP] 一致）
-D SERIAL_FLASHER_INTERFACE_UART=1
-D SERIAL_FLASHER_BOOT_HOLD_TIME_MS=50
-D SERIAL_FLASHER_RESET_HOLD_TIME_MS=100
-D MD5_ENABLED=1
-D FLASHER_DEBUG_PORT=2          ; UART2（OEPL 里 FLASHER_DEBUG_PORT 默认就是 2）
```

```c
// main.cpp 里传给 loader_port_esp32_init()
const loader_esp32_config_t config = {
    .baud_rate          = 115200,   // 起始波特率；connect 后再 change_transmission_rate(115200)
    .uart_port          = 2,        // UART2
    .uart_rx_pin        = 12,       // S3 RX ← C6 GPIO16 (UART0 TX)
    .uart_tx_pin        = 11,       // S3 TX → C6 GPIO17 (UART0 RX)
    .reset_trigger_pin  = 47,       // → C6 EN
    .gpio0_trigger_pin  = 21,       // → C6 GPIO9 (BOOT)
    .rx_buffer_size     = 0, .tx_buffer_size = 0, .queue_size = 0, .uart_queue = NULL,
};
```

烧录地址（C6 的 ESP-IDF 布局，来自 `../build/flash_args`）：

| 文件 | 地址 | 大小（本次编译） |
|---|---|---|
| `bootloader/bootloader.bin` | `0x0` | 22560 |
| `partition_table/partition-table.bin` | `0x8000` | 3072 |
| `esps3c6_cc2530.bin` | `0x10000` | 266400 |

## 3. 命令（Windows，cmd / PowerShell / git-bash 都行）

```bat
cd C:\Users\tyh21\Desktop\cc2530\esps3c6-cc2530\s3_flasher

:: 0)（C6 固件重编过才需要）重新生成内嵌数组：../build 的 3 个 bin → include/flash_files_c6.h
python tools\gen_flash_header.py

:: 1) 编译 + 通过 USB-C（S3 原生 USB，COM 口按实际改，之前实测是 COM24）把烧录器写进 S3
pio run -t upload --upload-port COM24

:: 2) 看日志：S3 上电后自动烧 C6；烧完会转发 C6 的串口日志
pio device monitor -p COM24 -b 115200
```

（PlatformIO 在这台机器上：`C:\Users\tyh21\.platformio\penv\Scripts\pio.exe`，`pio` 不在 PATH 就直接写全路径。）

预期串口输出：

```
 s3_flasher: ESP32-S3 -> ESP32-C6 (802.15.4 radio FW)
UART2  S3_TX=GPIO11 -> C6 GPIO17(RX), S3_RX=GPIO12 <- C6 GPIO16(TX)
C6 EN=GPIO47 (reset), C6 BOOT/GPIO9=GPIO21
baud=115200  chunk=1024  MD5_ENABLED=1
  [0] bootloader.bin         @ 0x00000  22560 bytes
  [1] partition-table.bin    @ 0x08000  3072 bytes
  [2] esps3c6_cc2530.bin     @ 0x10000  266400 bytes
[C6] connected to ROM bootloader
[C6] target = ESP32-C6
[C6] flashing bootloader.bin         @ 0x00000  (22560 bytes)
  ...
[C6] bootloader.bin         verified
[C6] flashing partition-table.bin    @ 0x08000  (3072 bytes)
[C6] partition-table.bin    verified
[C6] flashing esps3c6_cc2530.bin     @ 0x10000  (266400 bytes)
[C6] esps3c6_cc2530.bin     verified
[C6] >>> C6 flash OK <<<
[C6] reset -> running firmware; forwarding C6 UART0 log
I (xxx) RF: 802.15.4 ready ch=20 pan=0xCAFE short=0x1213 ...
```

## 4. 烧录时序（esp-serial-flasher 内部，了解即可）

1. `loader_port_esp32_init()`：装 UART2（115200 8N1，TX=11/RX=12），把 GPIO47 / GPIO21 设成输出+上拉。
2. `esp_loader_connect()`：`loader_port_enter_bootloader()` → GPIO21 拉低 → 拉低 GPIO47 复位 C6 →
   保持 `SERIAL_FLASHER_BOOT_HOLD_TIME_MS`(50ms) → GPIO21 放开；C6 的 ROM 在 UART0 上发同步帧 → 握手成功。
3. `esp_loader_get_target()` 应为 `ESP32C6_CHIP`。
4. 每个 bin：`esp_loader_flash_start(addr, size, 1024)` → 循环 `esp_loader_flash_write(1024字节)` →
   `esp_loader_flash_verify()`（ROM 算 MD5 回传，主机比对）。
5. `loader_port_esp32_deinit()` + `esp_loader_reset_target()` → 拉低 GPIO47 复位 C6 进新固件。

## 5. 常见问题

- **connect failed**：先确认没别的程序占着 C6 的 UART0（板上没有别的驱动），再查引脚
  （S3 GPIO11→C6 GPIO17、GPIO12←C6 GPIO16、GPIO47→EN、GPIO21→GPIO9）；C6 的 EN 上拉电阻/按钮是否正常。
- **MD5 不匹配 / 写失败**：通常是 C6 供电或走线干扰；重试几次一般会过（本固件烧的是 292KB，每次 ~5-10 秒）。
- **烧完 C6 没起来**：再按一下 S3 复位；或检查 C6 是否真的从 0x0 起动（bootloader 在 0x0）。
- **想换 C6 固件**：改 `../main/*` 后重新 `idf.py build`（在上一级目录），再跑
  `python tools\gen_flash_header.py` → `pio run -t upload --upload-port COM24`。
- 烧完本固件后，S3 就不再是 OpenEPaperLink AP 了（它要换回 OEPL 固件才会再当 AP）。
  反过来，若 S3 现在跑着 OEPL 3.01，也可以不改 S3，直接用它自带的
  `POST http://<AP_IP>/update_c6?url=http://<PC_IP>:<PORT>/` 烧 C6（需要
  `firmware_C6.json` 清单 + HTTP/1.1 的静态服务器，详见上一级 README 4.2）。

## 6. 文件

```
s3_flasher/
├─ platformio.ini                 # 板级参数 + esp-serial-flasher 的宏/引脚
├─ src/main.cpp                   # 烧录主流程（connect → 3 个 bin → verify → 复位 → 日志转发）
├─ include/flash_files_c6.h       # 自动生成：3 个 C6 bin 的 C 数组（292032 字节）
├─ lib/esp-serial-flasher/        # OEPL 同款 esp-serial-flasher（Arduino 端口 esp32_port.c）
└─ tools/gen_flash_header.py      # ../build → include/flash_files_c6.h 的转换脚本
```