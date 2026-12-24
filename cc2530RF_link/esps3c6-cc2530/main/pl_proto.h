/**
 * @file    pl_proto.h
 * @brief   pic_link 协议常量（从 cc2530_RF_link/cc2530_LG213/src/pl_proto.h 移植）
 *
 * 本工程里 C6 扮演原来 CC2530 网关的「射频 + 转发」角色：
 *
 *   PC / S3 --UART(A5 5A 帧, 115200)--> ESP32-C6 --IEEE 802.15.4--> CC2530 节点
 *
 * 与 CC2530 网关保持完全相同的两个协议层：
 *
 * 1) UART 帧 (S3 <-> C6)，和 PC(pic_push.py) <-> CC2530 网关一模一样：
 *      A5 5A | LEN_H LEN_L | TYPE | PAYLOAD(LEN) | CRC_H CRC_L
 *      LEN = PAYLOAD 字节数 (最大 104)
 *      CRC16-CCITT (poly 0x1021, init 0xFFFF)，覆盖 TYPE + PAYLOAD
 *
 * 2) RF 载荷 (C6 -> CC2530 节点，BasicRF 单播帧的 MAC payload)：
 *      TYPE | SEQ_H SEQ_L | LEN | DATA(LEN) | CRC_H CRC_L
 *      CRC 覆盖 TYPE..DATA；最大 4+96+2 = 102 字节
 *      外层 802.15.4 帧由 radio802154.c 按 TI BasicRF 的格式拼：
 *      FCF=0x8861 (data, AR=1, PAN 压缩, 短地址), 硬件 CRC, 依赖 802.15.4 MAC ACK
 */
#ifndef __PL_PROTO_H__
#define __PL_PROTO_H__

#include <stdint.h>
#include <stddef.h>
#include "sdkconfig.h"

/* ==================== UART 帧 (S3 <-> C6) ==================== */
#define PL_U_SYNC_H     0xA5
#define PL_U_SYNC_L     0x5A
#define PL_U_MAX_PAY    104

#define PL_U_START      0x01    /* P: 总长 2B (大端)          -> ACK(0xFFFF) */
#define PL_U_DATA       0x02    /* P: SEQ_H SEQ_L LEN DATA.. CRC_H CRC_L
                                       (块 CRC 覆盖 SEQ+LEN+DATA) -> ACK(seq) */
#define PL_U_END        0x03    /* P: 空                      -> ACK(0xFFFF) */
#define PL_U_TIME       0x04    /* P: Y_H Y_L 月 日 时 分 秒 (7B) -> ACK(0xFFFF) */
#define PL_U_ACK        0x80    /* P: SEQ_H SEQ_L (END/START/TIME 用 0xFFFF) */
#define PL_U_NAK        0x81    /* P: SEQ_H SEQ_L (本固件不发，保留) */

/* ==================== RF 载荷里的类型 ==================== */
#define PL_R_START      0x11
#define PL_R_DATA       0x12
#define PL_R_END        0x13
#define PL_R_TIME       0x14

#define PL_TIME_LEN     7
#define PL_CHUNK        96      /* 每包图数据（仅作长度上限校验用） */

/* ==================== 网络参数（来自 Kconfig，默认 = CC2530 侧 pl_proto.h） ==================== */
#define PL_CHANNEL      CONFIG_PL_CHANNEL
#define PL_PAN_ID       CONFIG_PL_PAN_ID
#define PL_ADDR_GATEWAY CONFIG_PL_ADDR_GATEWAY

/* ==================== API ==================== */
uint16_t pl_crc16(const uint8_t *p, size_t len);

#endif /* __PL_PROTO_H__ */