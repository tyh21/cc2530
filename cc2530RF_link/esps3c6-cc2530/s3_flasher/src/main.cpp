/**
 * @file    main.cpp
 * @brief   s3_flasher —— 在 ESP32-S3（S3_C6_NanoAP 的 S3 侧）上用 esp-serial-flasher
 *          通过板内调试串口 + EN/BOOT 把 ESP32-C6 刷成我们的自定义 802.15.4 电台固件
 *          (esps3c6-cc2530：build/bootloader、partition-table、esps3c6_cc2530.bin)
 *
 * 硬件连接（S3_C6_NanoAP，ATC1441 版）：
 *      S3 GPIO11 (TX) ---> C6 GPIO17 (UART0 RX)      调试串口，烧录/日志
 *      S3 GPIO12 (RX) <--- C6 GPIO16 (UART0 TX)
 *      S3 GPIO47       ---> C6 EN（拉低复位）
 *      S3 GPIO21       ---> C6 GPIO9（BOOT，拉低进下载模式）
 *
 * 用到的 esp-serial-flasher 配置（和 OEPL 官方 S3_C6_NanoAP 固件一致，
 * 该值来自 OpenEPaperLink/ESP32_AP-Flasher/platformio.ini [env:ESP32_S3_C6_NANO_AP]）：
 *      uart_port        = 2        (FLASHER_DEBUG_PORT 默认 2)
 *      uart_rx_pin      = 12       (FLASHER_DEBUG_TXD，接 C6 UART0 TX=GPIO16)
 *      uart_tx_pin      = 11       (FLASHER_DEBUG_RXD，接 C6 UART0 RX=GPIO17)
 *      reset_trigger_pin= 47       (FLASHER_AP_RESET  -> C6 EN)
 *      gpio0_trigger_pin= 21       (FLASHER_DEBUG_PROG -> C6 GPIO9)
 *      baud_rate        = 115200   (connect 之后再 change_transmission_rate(115200))
 *      SERIAL_FLASHER_INTERFACE_UART = 1
 *      SERIAL_FLASHER_BOOT_HOLD_TIME_MS  = 50
 *      SERIAL_FLASHER_RESET_HOLD_TIME_MS = 100
 *      MD5_ENABLED = 1
 *
 * 烧录流程（复位进 ROM 下载模式 -> connect -> 逐文件 erase/write/verify -> 复位 C6）：
 *      bootloader.bin        @ 0x0
 *      partition-table.bin   @ 0x8000
 *      esps3c6_cc2530.bin    @ 0x10000
 *
 * 运行方式：S3 上电即自动烧录；完成后把 C6 里的 UART0 日志转发到 S3 的 USB-CDC
 * （和 OEPL 的 "把 C6 串口转发到 COM 口" 一样）。
 * 串口（USB-CDC，115200）：
 *      烧录成功 -> "C6 flash OK ..."；失败 -> 打印错误码并停在循环里等复位重试。
 */
#include <Arduino.h>
#include <string.h>
#include "esp32_port.h"
#include "esp_loader.h"
#include "flash_files_c6.h"

/* ---------------- 板级配置（改这里即可） ---------------- */
#ifndef FLASHER_DEBUG_PORT
#define FLASHER_DEBUG_PORT 2
#endif

#define S3_TO_C6_UART_PORT    FLASHER_DEBUG_PORT
#define S3_TO_C6_TX_PIN       11   /* S3 GPIO11 -> C6 GPIO17 (C6 UART0 RX) */
#define S3_TO_C6_RX_PIN       12   /* S3 GPIO12 <- C6 GPIO16 (C6 UART0 TX) */
#define C6_EN_PIN             47   /* S3 GPIO47 -> C6 EN */
#define C6_BOOT_PIN           21   /* S3 GPIO21 -> C6 GPIO9 (BOOT) */

#define C6_FLASH_BAUD         115200
#define C6_FLASH_CHUNK        1024   /* esp-serial-flasher 单块大小（1024/2048/4096） */

/* ---------------- 要烧的 3 个 bin（顺序 = 烧录顺序） ---------------- */
struct flash_item_t {
    const char *name;
    const uint8_t *data;
    uint32_t size;
    uint32_t addr;
};

static const flash_item_t kFlashItems[] = {
    { "bootloader.bin",      bin_c6_bootloader, BIN_C6_BOOTLOADER_SIZE, BIN_C6_BOOTLOADER_ADDR },
    { "partition-table.bin", bin_c6_partition,  BIN_C6_PARTITION_SIZE,  BIN_C6_PARTITION_ADDR  },
    { "esps3c6_cc2530.bin",  bin_c6_app,        BIN_C6_APP_SIZE,        BIN_C6_APP_ADDR        },
};
#define N_FLASH_ITEMS (sizeof(kFlashItems) / sizeof(kFlashItems[0]))

/* ---------------- 烧录 ---------------- */
static const char *err_name(esp_loader_error_t e)
{
    switch (e) {
    case ESP_LOADER_SUCCESS:             return "OK";
    case ESP_LOADER_ERROR_FAIL:          return "FAIL";
    case ESP_LOADER_ERROR_TIMEOUT:       return "TIMEOUT";
    case ESP_LOADER_ERROR_IMAGE_SIZE:    return "IMAGE_SIZE";
    case ESP_LOADER_ERROR_INVALID_MD5:   return "INVALID_MD5";
    case ESP_LOADER_ERROR_INVALID_PARAM: return "INVALID_PARAM";
    case ESP_LOADER_ERROR_INVALID_TARGET:return "INVALID_TARGET";
    case ESP_LOADER_ERROR_UNSUPPORTED_CHIP: return "UNSUPPORTED_CHIP";
    case ESP_LOADER_ERROR_UNSUPPORTED_FUNC: return "UNSUPPORTED_FUNC";
    case ESP_LOADER_ERROR_INVALID_RESPONSE: return "INVALID_RESPONSE";
    default:                             return "?";
    }
}

static esp_loader_error_t c6_flash_binary(const flash_item_t *it)
{
    static uint8_t payload[C6_FLASH_CHUNK];

    Serial.printf("[C6] flashing %-20s @ 0x%05X  (%lu bytes)\n",
                  it->name, (unsigned)it->addr, (unsigned long)it->size);

    /* 1) erase + begin */
    esp_loader_error_t err = esp_loader_flash_start(it->addr, it->size, C6_FLASH_CHUNK);
    if (err != ESP_LOADER_SUCCESS) {
        Serial.printf("[C6] flash_start failed: %d (%s)\n", (int)err, err_name(err));
        return err;
    }

    /* 2) write，每次 1024 字节（payload 用 RAM 缓冲，esp_loader_flash_write 会就地填充 0xFF） */
    uint32_t written = 0;
    uint32_t last_pct = 0;
    while (written < it->size) {
        uint32_t n = it->size - written;
        if (n > C6_FLASH_CHUNK) n = C6_FLASH_CHUNK;
        memcpy(payload, it->data + written, n);

        err = esp_loader_flash_write(payload, n);
        if (err != ESP_LOADER_SUCCESS) {
            Serial.printf("\n[C6] flash_write failed @ %lu: %d (%s)\n",
                          (unsigned long)written, (int)err, err_name(err));
            return err;
        }

        written += n;
        uint32_t pct = (uint32_t)((uint64_t)written * 100 / it->size);
        if (pct >= last_pct + 10) {
            last_pct = pct;
            Serial.printf("  %3lu%%\n", (unsigned long)pct);
        }
    }

    /* 3) MD5 校验（ROM 对整段 image 算 md5 和主机端比对） */
    err = esp_loader_flash_verify();
    if (err != ESP_LOADER_SUCCESS) {
        Serial.printf("[C6] md5 verify failed: %d (%s)\n", (int)err, err_name(err));
        return err;
    }
    Serial.printf("[C6] %-20s verified\n", it->name);
    return ESP_LOADER_SUCCESS;
}

/* ---------------- C6 日志转发（烧完后用） ---------------- */
static void c6_log_forward_forever(void)
{
    /* 把 UART2 从 esp-serial-flasher 手里接管回来，原样转发到 USB-CDC */
    Serial.printf("[C6] reset -> running firmware; forwarding C6 UART0 log\n");
    Serial2.end();
    Serial2.begin(115200, SERIAL_8N1, S3_TO_C6_RX_PIN, S3_TO_C6_TX_PIN);
    for (;;) {
        while (Serial2.available()) {
            Serial.write((uint8_t)Serial2.read());
        }
        if (Serial.available()) {           /* 主机敲的字符也送给 C6 的 UART0 */
            Serial2.write((uint8_t)Serial.read());
        }
        delay(1);
    }
}

void setup()
{
    Serial.begin(115200);
    delay(2500);   /* 等 USB-CDC 主机连上 */

    Serial.println();
    Serial.println("======================================================");
    Serial.println(" s3_flasher: ESP32-S3 -> ESP32-C6 (802.15.4 radio FW)");
    Serial.println("======================================================");
    Serial.printf("UART%d  S3_TX=GPIO%d -> C6 GPIO17(RX), S3_RX=GPIO%d <- C6 GPIO16(TX)\n",
                  S3_TO_C6_UART_PORT, S3_TO_C6_TX_PIN, S3_TO_C6_RX_PIN);
    Serial.printf("C6 EN=GPIO%d (reset), C6 BOOT/GPIO9=GPIO%d\n", C6_EN_PIN, C6_BOOT_PIN);
    Serial.printf("baud=%d  chunk=%d  MD5_ENABLED=%d\n",
                  C6_FLASH_BAUD, C6_FLASH_CHUNK, MD5_ENABLED);
    for (unsigned i = 0; i < N_FLASH_ITEMS; i++) {
        Serial.printf("  [%u] %-20s @ 0x%05X  %lu bytes\n", i,
                      kFlashItems[i].name, (unsigned)kFlashItems[i].addr,
                      (unsigned long)kFlashItems[i].size);
    }

    /* ---- 1) 初始化 esp-serial-flasher 的 ESP32 端口 ---- */
    const loader_esp32_config_t config = {
        .baud_rate = C6_FLASH_BAUD,
        .uart_port = S3_TO_C6_UART_PORT,
        .uart_rx_pin = S3_TO_C6_RX_PIN,
        .uart_tx_pin = S3_TO_C6_TX_PIN,
        .reset_trigger_pin = C6_EN_PIN,
        .gpio0_trigger_pin = C6_BOOT_PIN,
        .rx_buffer_size = 0,
        .tx_buffer_size = 0,
        .queue_size = 0,
        .uart_queue = NULL,
    };
    if (loader_port_esp32_init(&config) != ESP_LOADER_SUCCESS) {
        Serial.println("[C6] loader_port_esp32_init failed — UART init error");
        goto halt;
    }

    /* ---- 2) 进下载模式 + 握手（esp_loader_connect 内部会拉 BOOT/复位时序） ---- */
    {
        esp_loader_connect_args_t connect_args = ESP_LOADER_CONNECT_DEFAULT();
        esp_loader_error_t err = esp_loader_connect(&connect_args);
        if (err != ESP_LOADER_SUCCESS) {
            Serial.printf("[C6] connect failed: %d (%s)\n", (int)err, err_name(err));
            Serial.println("[C6] 检查: C6 EN=GPIO47 / BOOT=GPIO21 / UART GPIO11(TX)-GPIO12(RX) 是否接对");
            goto halt;
        }
        Serial.println("[C6] connected to ROM bootloader");

        if (esp_loader_get_target() != ESP32C6_CHIP) {
            Serial.printf("[C6] wrong target chip (id=%d), expect ESP32-C6\n",
                          (int)esp_loader_get_target());
            goto halt;
        }
        Serial.println("[C6] target = ESP32-C6");

        /* 可选：提高传输率（connect 后，两边一起切） */
        err = esp_loader_change_transmission_rate(C6_FLASH_BAUD);
        if (err == ESP_LOADER_SUCCESS) {
            loader_port_change_transmission_rate(C6_FLASH_BAUD);
        }
    }

    /* ---- 3) 逐个烧 3 个 bin ---- */
    for (unsigned i = 0; i < N_FLASH_ITEMS; i++) {
        if (c6_flash_binary(&kFlashItems[i]) != ESP_LOADER_SUCCESS) {
            Serial.println("[C6] FLASH FAILED — 保持复位 C6，可重新上电 S3 再试");
            goto halt;
        }
    }

    /* ---- 4) 复位 C6 让它跑我们的固件 ---- */
    loader_port_esp32_deinit();
    esp_loader_reset_target();
    Serial.println("[C6] >>> C6 flash OK <<<");
    Serial.println("[C6] now: C6 802.15.4 radio FW (esps3c6-cc2530) is running");

    c6_log_forward_forever();

halt:
    for (;;) delay(1000);
}

void loop()
{
    /* 不会走到这里：setup() 里进入转发循环或停住 */
}