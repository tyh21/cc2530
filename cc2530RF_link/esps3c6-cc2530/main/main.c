/**
 * @file    main.c
 * @brief   esps3c6-cc2530 —— ESP32-C6 自定义 802.15.4 电台固件（pic_link / CC2530 网关替代）
 *
 * 架构（方案 A）：
 *
 *   ESP32-S3（主机: WiFi / 网页 / 串口协议）  <-- UART1 115200 -->  ESP32-C6（本固件: 802.15.4 电台 + PL 转发）
 *                                                                          |
 *                                                                     IEEE 802.15.4 (ch20, PAN 0xCAFE, 短地址 0x1213)
 *                                                                          |
 *                                                                 CC2530 节点 (BasicRF, 0xB420 / 0x1290 / 0xB290 ...)
 *
 * 本固件把 UART1 上收到的「A5 5A 帧」（和 PC pic_push 工具发给 CC2530 网关的完全一样）
 * 原样转成 802.15.4 RF 发给 CC2530 节点，再把 ACK 回给上位机。
 *
 * 日志: ESP_LOG 走 C6 的 UART0（GPIO16=TX / GPIO17=RX），NanoAP 板上接到 S3 的调试串口
 *       （S3 RX=GPIO12 ← C6 GPIO16，S3 TX=GPIO11 → C6 GPIO17），OEPL 的 S3 固件会把它转发到
 *       USB 串口（COM 口 115200）。
 */
#include "esp_log.h"
#include "uart_link.h"
#include "radio802154.h"
#include "pl_gateway.h"
#include "pl_proto.h"

static const char *TAG = "MAIN";

void app_main(void)
{
    ESP_LOGI(TAG, "==============================================");
    ESP_LOGI(TAG, " pic_link 802.15.4 gateway (ESP32-C6)");
    ESP_LOGI(TAG, " ch=%d pan=0x%04X gw=0x%04X nodes=0x%04X/0x%04X/0x%04X/0x%04X",
             (int)PL_CHANNEL, (unsigned)PL_PAN_ID, (unsigned)PL_ADDR_GATEWAY,
             (unsigned)CONFIG_PL_NODE_ADDR_1, (unsigned)CONFIG_PL_NODE_ADDR_2,
             (unsigned)CONFIG_PL_NODE_ADDR_3, (unsigned)CONFIG_PL_NODE_ADDR_4);
    ESP_LOGI(TAG, "==============================================");

    uart_link_init();
    radio_init();

    ESP_LOGI(TAG, "[GW] READY");

    pl_gateway_run();       /* 永不返回 */
}