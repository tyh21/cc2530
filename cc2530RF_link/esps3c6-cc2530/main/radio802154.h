/**
 * @file    radio802154.h
 * @brief   ESP32-C6 IEEE 802.15.4 电台层（兼容 TI BasicRF 的空中帧格式）
 */
#ifndef __RADIO802154_H__
#define __RADIO802154_H__

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* 初始化 802.15.4：信道/PAN/短地址按 Kconfig，开 rx-on-when-idle + 自动 ACK */
void radio_init(void);

/**
 * @brief 发一包 PL RF 载荷（TYPE|SEQ|LEN|DATA|CRC）到节点短地址 dst_short
 *
 * 按 TI BasicRF 的格式拼 802.15.4 数据帧：
 *   FCF = 0x8861 (data frame, ACK request, PAN ID 压缩, 源/目的 16-bit 短地址)
 *   长度字段 = 9 + payload（FCS 由 C6 硬件补，和 CC2530 硬件补 FCS 等效）
 *   同步等节点回 802.15.4 MAC ACK（CC2530 侧 AUTO_ACK，与 basicRfSendPacket 语义一致）
 *
 * @return true = 收到 MAC ACK（节点射频层已收到且 CRC 通过）；false = 无 ACK/发送失败
 */
bool radio_tx(uint16_t dst_short, const uint8_t *payload, size_t len);

/* 统计（只供日志/调试） */
uint32_t radio_stat_rx(void);
uint32_t radio_stat_tx_ok(void);
uint32_t radio_stat_tx_fail(void);

#endif /* __RADIO802154_H__ */