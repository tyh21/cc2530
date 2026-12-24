/**
 * @file    pl_proto.h
 * @brief   pic_link 协议常量 —— 从 cc2530_RF_link/cc2530_blozi420/src/pl_proto.h 移植
 *
 * 本工程里 ESP32-S3 扮演「上位机」的角色（原来 PC 上 pic_push_420.py 干的事）：
 *
 *   S3(本固件) --UART1(A5 5A 帧, 115200)--> ESP32-C6(802.15.4 电台) --802.15.4--> CC2530 节点
 *
 * 与 CC2530 网关保持完全相同的 UART 帧协议：
 *      A5 5A | LEN_H LEN_L | TYPE | PAYLOAD(LEN 字节) | CRC_H CRC_L
 *      LEN = PAYLOAD 字节数 (最大 104)
 *      CRC16-CCITT (poly 0x1021, init 0xFFFF)，覆盖 TYPE + PAYLOAD
 *
 * 统一图源（blozi420 / LG213_only420 节点）:
 *      400 x 300 黑白位图, 行优先位流, MSB first, bit=1 黑
 *      15000 字节 = 157 块 x 96B (末块 24B)
 */
#ifndef __PL_PROTO_H__
#define __PL_PROTO_H__

#include <stdint.h>
#include <stddef.h>

/* ==================== 统一图源 ==================== */
#define PL_IMG_W        400
#define PL_IMG_H        300
#define PL_IMG_BYTES    ((PL_IMG_W * PL_IMG_H) / 8)                 /* 15000 */
#define PL_CHUNK        96                                          /* 每包图数据 */
#define PL_N_CHUNKS     ((PL_IMG_BYTES + PL_CHUNK - 1) / PL_CHUNK)  /* 157 */
#define PL_LAST_LEN     (PL_IMG_BYTES - (PL_N_CHUNKS - 1) * PL_CHUNK) /* 24 */

/* ==================== UART 帧 (S3 <-> C6) ==================== */
#define PL_U_SYNC_H     0xA5
#define PL_U_SYNC_L     0x5A
#define PL_U_MAX_PAY    104

#define PL_U_START      0x01    /* P: 总长 2B (大端)          -> ACK(0xFFFF) */
#define PL_U_DATA       0x02    /* P: SEQ_H SEQ_L LEN DATA.. CRC_H CRC_L
                                       (块 CRC 覆盖 SEQ+LEN+DATA) -> ACK(seq) */
#define PL_U_END        0x03    /* P: 空                      -> ACK(0xFFFF) */
#define PL_U_TIME       0x04    /* P: Y_H Y_L 月 日 时 分 秒 (7B) -> ACK(0xFFFF) */
#define PL_U_ACK        0x80    /* P: SEQ_H SEQ_L (START/END/TIME 用 0xFFFF) */
#define PL_U_NAK        0x81    /* P: SEQ_H SEQ_L */

/* ==================== API ==================== */
/* CRC16-CCITT (poly 0x1021, init 0xFFFF) —— 与 CC2530 侧 pl_crc16 完全一致 */
uint16_t pl_crc16(const uint8_t *p, size_t len);

#endif /* __PL_PROTO_H__ */