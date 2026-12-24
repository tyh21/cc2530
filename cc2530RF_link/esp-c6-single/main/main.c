/**
 * @file    main.c
 * @brief   esp-c6-single —— 单个 ESP32-C6 的 pic_link 网关 + 推图机
 *
 * 原来两台（S3 的 s3_pusher + C6 的 esps3c6-cc2530）干的事，现在一颗 C6 全干：
 *
 *   PC 浏览器 (tools/image_pusher.html, Web Serial)
 *        │  USB 串口（默认 UART0 GPIO16/17 + 板载 CH343，或可选 USB Serial/JTAG）
 *        ▼
 *   ESP32-C6（本固件：控制台 + 网关 + 推图机）
 *        │  IEEE 802.15.4  ch20 / PAN 0xCAFE / 短地址 0x1213
 *        ▼
 *   CC2530 节点（blozi420 0xB420，BasicRF 协议）
 *
 * 三种用法：
 *   1) 网页推图 : image_pusher.html 经 Web Serial 发 A5 5A 帧（START/DATA/END）→ 本固件收 → 802.15.4 推给节点
 *   2) 本地自推 : 内嵌 400x300 演示图（image_data.c），上电 2 秒自动推一次；控制台输入 p 再推
 *   3) 控制台   : 同一个 USB 口敲命令  p=推图  s=状态  r=重启  h=帮助
 *
 * 帧协议与 CC2530 网关 / pic_push_420.py 完全一致：
 *   A5 5A | LEN16 | TYPE | PAYLOAD | CRC16(TYPE+PAYLOAD)
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_ieee802154.h"

#include "pl_proto.h"
#include "pl_gateway.h"
#include "pl_host.h"
#include "uart_link.h"
#include "radio802154.h"
#include "image_data.h"

/* ==================== 本地推图（内嵌演示图） ==================== */

static uint32_t s_push_cnt;
static uint32_t s_push_ok;

static void do_push_demo(void)
{
    int r;

    s_push_cnt++;
    printf("\n[C6] 推图 #%lu: 演示图 %ux%u, %u 字节\n",
           (unsigned long)s_push_cnt, PL_DEMO_IMG_W, PL_DEMO_IMG_H,
           (unsigned)PL_DEMO_IMG_BYTES);

    r = pl_push_image_retry(PL_DEMO_IMAGE, PL_DEMO_IMG_BYTES, CONFIG_PL_RETRIES);
    if (r == PL_PUSH_OK) {
        s_push_ok++;
        printf("[C6] 完成! 节点开始刷屏 (blozi420 全刷 ~3s)\n");
    } else {
        printf("[C6] 失败 (err=%d)。查: 节点上电? 就是 blozi420 固件? ch=%d pan=0x%04X 节点=0x%04X?\n",
               r, (int)PL_CHANNEL, (unsigned)PL_PAN_ID, (unsigned)CONFIG_PL_NODE_ADDR_1);
    }
}

/* ==================== 控制台命令 ==================== */

static void print_help(void)
{
    printf("\n命令:\n");
    printf("  p / push    再推一次演示图 (400x300, 15000 B)\n");
    printf("  s / status  状态\n");
    printf("  r / reboot  重启 C6\n");
    printf("  d <ms>      DATA 块间节拍 (当前见 s)\n");
    printf("  w <ms>      START 后等节点擦 Flash 的时间\n");
    printf("  n <k>       每块 DATA 盲重发次数 (1..10)\n");
    printf("  t <dbm>     802.15.4 发射功率 (-10..20)\n");
    printf("  h / help    本帮助\n");
    printf("  (网页推图: 用 tools/image_pusher.html 通过 Web Serial 连本 USB 串口发图)\n");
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
        printf("\n[C6] uptime=%lu ms, push=%lu, ok=%lu\n",
               (unsigned long)(esp_timer_get_time() / 1000),
               (unsigned long)s_push_cnt, (unsigned long)s_push_ok);
        printf("[C6] 802.15.4: ch=%d pan=0x%04X gw=0x%04X nodes=0x%04X/0x%04X/0x%04X/0x%04X\n",
               (int)PL_CHANNEL, (unsigned)PL_PAN_ID, (unsigned)PL_ADDR_GATEWAY,
               (unsigned)CONFIG_PL_NODE_ADDR_1, (unsigned)CONFIG_PL_NODE_ADDR_2,
               (unsigned)CONFIG_PL_NODE_ADDR_3, (unsigned)CONFIG_PL_NODE_ADDR_4);
        printf("[C6] 演示图: %dx%d, %d 字节 (%d 块 x %d, 末块 %d)\n",
               PL_DEMO_IMG_W, PL_DEMO_IMG_H, (int)PL_DEMO_IMG_BYTES,
               (int)PL_N_CHUNKS, (int)PL_CHUNK, (int)PL_LAST_LEN);
        printf("[C6] RF 统计: rx=%lu tx_ok=%lu tx_fail=%lu\n",
               (unsigned long)radio_stat_rx(),
               (unsigned long)radio_stat_tx_ok(),
               (unsigned long)radio_stat_tx_fail());
        printf("[C6] 可调参数: pace=%d ms, start_wait=%d ms, repeat=%d, txpower=%d dBm\n",
               pl_gateway_get_pace_ms(), pl_gateway_get_start_wait_ms(),
               pl_gateway_get_repeat(), (int)esp_ieee802154_get_txpower());
    } else if (strcmp(s, "h") == 0 || strcmp(s, "help") == 0 || strcmp(s, "?") == 0) {
        print_help();
    } else if (strcmp(s, "r") == 0 || strcmp(s, "reboot") == 0) {
        printf("\n[C6] 重启 ...\n");
        vTaskDelay(pdMS_TO_TICKS(100));
        esp_restart();
    } else if (s[0] == 'd' && (s[1] == ' ' || s[1] == '\t') && s[2]) {
        int v = atoi(s + 2);
        pl_gateway_set_pace_ms(v);
        printf("\n[C6] pace = %d ms\n", pl_gateway_get_pace_ms());
    } else if (s[0] == 'w' && (s[1] == ' ' || s[1] == '\t') && s[2]) {
        int v = atoi(s + 2);
        pl_gateway_set_start_wait_ms(v);
        printf("\n[C6] start wait = %d ms\n", pl_gateway_get_start_wait_ms());
    } else if (s[0] == 'n' && (s[1] == ' ' || s[1] == '\t') && s[2]) {
        int v = atoi(s + 2);
        pl_gateway_set_repeat(v);
        printf("\n[C6] repeat = %d\n", pl_gateway_get_repeat());
    } else if (s[0] == 't' && (s[1] == ' ' || s[1] == '\t') && s[2]) {
        int v = atoi(s + 2);
        if (v < -10) v = -10;
        if (v > 20) v = 20;
        esp_ieee802154_set_txpower((int8_t)v);
        printf("\n[C6] txpower = %d dBm\n", (int)esp_ieee802154_get_txpower());
    } else {
        printf("\n[C6] 未知命令: %s  (h = help)\n", s);
    }
}

/* ==================== app_main ==================== */

void app_main(void)
{
    char line[64];
    int n = 0;
    int sync_wait = 0;          /* 1 = 上一个字节是 0xA5，等 0x5A */

    uart_link_init();

    printf("\n\n");
    printf("=======================================================\n");
    printf("  esp-c6-single : 单 ESP32-C6 的 pic_link 网关 + 推图机\n");
    printf("  802.15.4: ch=%d pan=0x%04X gw=0x%04X nodes=0x%04X/0x%04X/0x%04X/0x%04X\n",
           (int)PL_CHANNEL, (unsigned)PL_PAN_ID, (unsigned)PL_ADDR_GATEWAY,
           (unsigned)CONFIG_PL_NODE_ADDR_1, (unsigned)CONFIG_PL_NODE_ADDR_2,
           (unsigned)CONFIG_PL_NODE_ADDR_3, (unsigned)CONFIG_PL_NODE_ADDR_4);
    printf("  演示图: %ux%u, %u 字节 (%u 块 x %uB, 末块 %uB)\n",
           PL_DEMO_IMG_W, PL_DEMO_IMG_H, (unsigned)PL_DEMO_IMG_BYTES,
           (unsigned)PL_N_CHUNKS, (unsigned)PL_CHUNK, (unsigned)PL_LAST_LEN);
    printf("  控制台: UART0(115200)  p=推图 s=状态 r=重启 h=帮助\n");
    printf("=======================================================\n");

    radio_init();
    pl_gateway_init();

#if CONFIG_PL_AUTO_PUSH
    printf("[C6] 2 秒后自动推演示图...\n");
    vTaskDelay(pdMS_TO_TICKS(2000));
    do_push_demo();
#endif

    print_help();
    printf("\nC6> ");

    /* 主循环：USB 串口读字节
     *   - 0xA5 0x5A 开头 → 二进制「收图帧」(网页 Web Serial 发来) → pl_gateway_handle_serial_frame()
     *   - 其余按文本行 → 控制台命令 (p/s/r/h)
     */
    for (;;) {
        uint8_t c;
        if (!uart_link_read_byte(&c, 100)) {
            continue;
        }

        if (sync_wait) {
            sync_wait = 0;
            if (c == PL_U_SYNC_L) {
                pl_gateway_handle_serial_frame();
                printf("\nC6> ");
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
                printf("\nC6> ");
            }
            continue;
        }
        if (n < (int)sizeof(line) - 1) {
            line[n++] = (char)c;
        }
    }
}