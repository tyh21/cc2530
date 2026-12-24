/**
 * @file    main.c
 * @brief   s3_pusher —— ESP32-S3 控制 ESP32-C6 推图（pic_link 上位机固件）
 *
 * 方案 A 的 S3 端（C6 那边是 esps3c6-cc2530 的自定义 802.15.4 电台固件）：
 *
 *   S3(本固件, 上位机) --UART1 A5 5A 帧 115200--> ESP32-C6(802.15.4 电台) --> CC2530 节点
 *
 * 本固件干的事就是原来 PC 上 pic_push_420.py 干的事（协议完全一样）：
 *   1. START(总长 2B)      -> 等 ACK(0xFFFF)     [超时 20s, 重发 3 次]
 *   2. DATA x157 (每块 96B)-> 每块等 ACK(seq)    [超时 0.5s, 重发 3 次]
 *   3. END                 -> 等 ACK(0xFFFF)     [超时 0.5s, 重发 3 次]
 *   任一阶段失败 -> 整图重传 (pl_push_image_retry)
 *
 * 图片: main/image_data.c 内嵌的 400x300 演示图 PL_DEMO_IMAGE[15000]
 *       (bit=1 黑, 行优先 MSB first —— 与 pic_push_420.py 的 image_to_bits() 同格式)
 *
 * 交互: USB Serial/JTAG 控制台（USB-C -> PC 的 COM 口，115200）:
 *       上电 2 秒后自动推 1 次演示图；之后可输入命令:
 *         p / push   再推一次演示图
 *         s / status 状态
 *         h / help   帮助
 *
 * 硬件（NanoAP 板内已连好）:
 *   协议串口 UART1 : S3 GPIO14(TX) -> C6 GPIO2(RX); S3 GPIO13(RX) <- C6 GPIO3(TX)
 *   调试串口 UART2 : S3 GPIO11(TX) -> C6 GPIO17(C6 UART0 RX);
 *                    S3 GPIO12(RX) <- C6 GPIO16(C6 UART0 TX)   （C6 日志转发）
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "esp_timer.h"

#include "driver/uart.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "driver/gpio.h"

#include "pl_proto.h"
#include "pl_host.h"
#include "uart_link.h"
#include "image_data.h"
#include "img_upload.h"

/* ==================== USB Serial/JTAG 控制台 (COM 口) ==================== */

static void usb_console_init(void)
{
    usb_serial_jtag_driver_config_t cfg = {
        .tx_buffer_size = 2048,
        .rx_buffer_size = 512,
    };
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&cfg));
    /* 让 VFS（printf 的输出）也走 driver：输出 + 读输入共用同一条 USB 通道 */
    usb_serial_jtag_vfs_use_driver();
}

/* ==================== C6 日志转发 (C6 UART0 -> S3 调试串口 -> USB 控制台) ==================== */
#if CONFIG_PL_C6_LOG_FORWARD

static void c6_log_task(void *arg)
{
    char line[200];
    int n = 0;
    uint8_t buf[128];

    (void)arg;
    for (;;) {
        int r = uart_read_bytes(UART_NUM_2, buf, sizeof(buf), pdMS_TO_TICKS(20));
        int i;

        for (i = 0; i < r; i++) {
            char c = (char)buf[i];
            if (c == '\r') {
                continue;
            }
            if (c == '\n') {
                if (n > 0) {
                    line[n] = 0;
                    printf("[C6] %s\n", line);
                    n = 0;
                }
            } else if (n < (int)sizeof(line) - 1) {
                line[n++] = c;
            }
        }
    }
}

static void c6_log_init(void)
{
    const uart_config_t cfg = {
        .baud_rate  = 115200,                  /* C6 的 UART0 = IDF 默认日志口 115200 */
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    ESP_ERROR_CHECK(uart_driver_install(UART_NUM_2, 2048, 0, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(UART_NUM_2, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(UART_NUM_2,
                                 CONFIG_PL_LOG_UART_TX_GPIO,
                                 CONFIG_PL_LOG_UART_RX_GPIO,
                                 UART_PIN_NO_CHANGE,
                                 UART_PIN_NO_CHANGE));
    xTaskCreate(c6_log_task, "c6log", 3072, NULL, 5, NULL);
}

#endif /* CONFIG_PL_C6_LOG_FORWARD */

/* ==================== 推图 ==================== */

static uint32_t s_push_cnt;
static uint32_t s_push_ok;

static void do_push_demo(void)
{
    int r;

    s_push_cnt++;
    printf("\n[S3] 推图 #%lu: 演示图 %ux%u, %u 字节\n",
           (unsigned long)s_push_cnt, PL_DEMO_IMG_W, PL_DEMO_IMG_H,
           (unsigned)PL_DEMO_IMG_BYTES);

    r = pl_push_image_retry(PL_DEMO_IMAGE, PL_DEMO_IMG_BYTES, CONFIG_PL_RETRIES);
    if (r == PL_PUSH_OK) {
        s_push_ok++;
        printf("[S3] 完成! 节点开始刷屏 (blozi420 全刷 ~3s)\n");
    } else {
        printf("[S3] 失败 (err=%d)。查: C6 固件在跑? S3 GPIO14->C6 GPIO2 / S3 GPIO13<-C6 GPIO3? 节点上电?\n", r);
    }
}

/* ==================== 控制台命令 ==================== */

static void print_help(void)
{
    printf("\n命令:\n");
    printf("  p / push    再推一次演示图 (400x300, 15000 B)\n");
    printf("  s / status  状态\n");
    printf("  r / reset   硬件复位 C6 (GPIO47=EN, GPIO21=BOOT) 再推一次\n");
    printf("  h / help    本帮助\n");
    printf("  (网页推图: 用 tools/image_pusher.html 通过 Web Serial 连本串口发图)\n");
}

/* C6 硬件复位：GPIO21 先置高（C6 GPIO9=BOOT 高 = 正常启动），
 * 然后 GPIO47 拉低 100ms → 拉高（C6 EN）。
 * NanoAP 板：S3 GPIO47 -> C6 EN, S3 GPIO21 -> C6 GPIO9 */
#define C6_EN_PIN    47
#define C6_BOOT_PIN  21

static void c6_hw_reset(void)
{
    const gpio_config_t io = {
        .pin_bit_mask = (1ULL << C6_EN_PIN) | (1ULL << C6_BOOT_PIN),
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);
    gpio_set_level(C6_BOOT_PIN, 1);        /* 正常启动，不进下载模式 */
    gpio_set_level(C6_EN_PIN, 0);           /* 复位 */
    vTaskDelay(pdMS_TO_TICKS(100));
    gpio_set_level(C6_EN_PIN, 1);           /* 放行，等 C6 启动 */
    vTaskDelay(pdMS_TO_TICKS(800));
}

static void handle_cmd(const char *s)
{
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    if (*s == 0) {
        return;
    }

    if (strcmp(s, "p") == 0 || strcmp(s, "push") == 0) {
        do_push_demo();
    } else if (strcmp(s, "s") == 0 || strcmp(s, "status") == 0) {
        printf("\n[S3] uptime=%lu ms, push=%lu, ok=%lu\n",
               (unsigned long)(esp_timer_get_time() / 1000),
               (unsigned long)s_push_cnt, (unsigned long)s_push_ok);
        printf("[S3] 协议串口 UART1: %d 8N1, TX=GPIO%d -> C6 GPIO2, RX=GPIO%d <- C6 GPIO3\n",
               CONFIG_PL_UART_BAUD, CONFIG_PL_UART_TX_GPIO, CONFIG_PL_UART_RX_GPIO);
        printf("[S3] 演示图: %dx%d, %d 字节 (%d 块 x %d, 末块 %d)\n",
               PL_DEMO_IMG_W, PL_DEMO_IMG_H, (int)PL_DEMO_IMG_BYTES,
               (int)PL_N_CHUNKS, (int)PL_CHUNK, (int)PL_LAST_LEN);
    } else if (strcmp(s, "h") == 0 || strcmp(s, "help") == 0 || strcmp(s, "?") == 0) {
        print_help();
    } else if (strcmp(s, "r") == 0 || strcmp(s, "reset") == 0) {
        printf("\n[S3] 硬件复位 C6 (GPIO%d=EN 拉低100ms, GPIO%d=BOOT 置高)...\n",
               C6_EN_PIN, C6_BOOT_PIN);
        c6_hw_reset();
        printf("[S3] C6 复位完成，等 1s 后推图\n");
        vTaskDelay(pdMS_TO_TICKS(1000));
        do_push_demo();
    } else {
        printf("\n[S3] 未知命令: %s  (h = help)\n", s);
    }
}

/* ==================== app_main ==================== */

void app_main(void)
{
    char line[64];
    int n = 0;

    usb_console_init();

    printf("\n\n");
    printf("=======================================================\n");
    printf("  s3_pusher : ESP32-S3 -> ESP32-C6 -> CC2530 推图\n");
    printf("  协议串口 UART1: %d 8N1, TX=GPIO%d, RX=GPIO%d\n",
           CONFIG_PL_UART_BAUD, CONFIG_PL_UART_TX_GPIO, CONFIG_PL_UART_RX_GPIO);
    printf("  演示图: %ux%u, %u 字节 (%u 块 x %uB, 末块 %uB)\n",
           PL_DEMO_IMG_W, PL_DEMO_IMG_H, (unsigned)PL_DEMO_IMG_BYTES,
           (unsigned)PL_N_CHUNKS, (unsigned)PL_CHUNK, (unsigned)PL_LAST_LEN);
    printf("=======================================================\n");

    uart_link_init();

#if CONFIG_PL_C6_LOG_FORWARD
    c6_log_init();
#endif

    /* 每次 S3 上电/复位后，先把 C6 干净地硬件复位一次：
     * S3 烧录/复位过程中 C6 的 EN/BOOT 引脚状态不定（ESP32-C6 可能被测进 download
     * 模式或状态不明），这里把 BOOT(GPIO21) 拉高 + EN(GPIO47) 脉冲，保证 C6 从
     * flash 正常启动。 */
    printf("[S3] 先硬件复位 C6 ...\n");
    c6_hw_reset();

#if CONFIG_PL_AUTO_PUSH
    printf("[S3] 2 秒后自动推演示图...\n");
    vTaskDelay(pdMS_TO_TICKS(2000));
    do_push_demo();
#endif

    print_help();
    printf("\nS3> ");

    {
        /* 控制台读循环：
         *   - 普通 ASCII 按行 -> 命令 (p/s/r/h)
         *   - 0xA5 0x5A 开头 -> 二进制“收图帧” (由 HTML 网页经 Web Serial 发来)
         */
        int sync_wait = 0;              /* 1 = 上一个字节是 0xA5，等 0x5A */

        for (;;) {
            uint8_t c;
            int r = usb_serial_jtag_read_bytes(&c, 1, pdMS_TO_TICKS(100));

            if (r <= 0) {
                continue;
            }

            if (sync_wait) {
                sync_wait = 0;
                if (c == PL_U_SYNC_L) {
                    img_upload_handle_frame();
                    printf("\nS3> ");
                    continue;
                }
                /* 不是 A5 5A：丢弃这个字节 */
                continue;
            }
            if (c == PL_U_SYNC_H) {
                sync_wait = 1;
                continue;
            }

            if (c == '\r' || c == '\n') {
                if (n > 0) {
                    line[n] = 0;
                    n = 0;
                    handle_cmd(line);
                    printf("\nS3> ");
                }
                continue;
            }
            if (n < (int)sizeof(line) - 1) {
                line[n++] = (char)c;
            }
        }
    }
}