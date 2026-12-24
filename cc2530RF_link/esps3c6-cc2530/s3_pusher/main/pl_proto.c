/**
 * @file    pl_proto.c
 * @brief   CRC16-CCITT (poly 0x1021, init 0xFFFF) —— 与 CC2530 侧 pl_crc16 完全一致
 */
#include "pl_proto.h"

uint16_t pl_crc16(const uint8_t *p, size_t len)
{
    uint16_t c = 0xFFFF;
    while (len--) {
        int i;
        c ^= (uint16_t)((uint16_t)(*p++) << 8);
        for (i = 0; i < 8; i++) {
            if (c & 0x8000) {
                c = (uint16_t)((c << 1) ^ 0x1021);
            } else {
                c = (uint16_t)(c << 1);
            }
        }
    }
    return c;
}