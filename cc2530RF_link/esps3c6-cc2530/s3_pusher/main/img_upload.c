/**
 * @file    img_upload.c
 * @brief   USB 串口收图 -> 推图（HTML 网页端 Web Serial 发来的 A5 5A 帧）
 *
 * 流程（和原 CC2530 网关 / pic_push_420.py 一样）：
 *   START(总长 2B)      -> 清缓冲，回 ACK(0xFFFF)
 *   DATA(seq,len,data)  -> 校验块 CRC -> 存 s_upbuf[seq*96..] -> 回 ACK(seq)
 *   END                 -> 收齐 15000B 才推图: 回 ACK(0xFFFF) 后 pl_push_image_retry()
 *
 * 全部从 USB Serial/JTAG (USB-C 的 COM 口) 读，S3 自己再经 UART1 -> C6 -> 802.15.4 -> 节点。
 */
#include "img_upload.h"
#include "pl_proto.h"
#include "pl_host.h"
#include "sdkconfig.h"

#include <string.h>
#include <stdio.h>
#include "driver/usb_serial_jtag.h"
#include "freertos/FreeRTOS.h"

/* ==================== 收图状态 ==================== */
static uint8_t  s_upbuf[PL_IMG_BYTES];      /* 收到的 400x300 位流 (15000 B) */
static uint16_t s_up_len;                   /* START 声明的总长 */
static uint16_t s_up_bytes;                 /* 已收字节 */
static uint8_t  s_up_in;                    /* 1 = 正在收图中 */

/* 收一帧 PAYLOAD 的工作缓冲 */
static uint8_t s_up_pay[PL_U_MAX_PAY + 1];

/* ==================== 小工具 ==================== */

static int up_read_byte(uint8_t *b, uint32_t timeout_ms)
{
    return usb_serial_jtag_read_bytes(b, 1, pdMS_TO_TICKS(timeout_ms));
}

/* 发 ACK/NAK: A5 5A 00 02 <type> SEQ_H SEQ_L CRC_H CRC_L */
static void up_send_ack(uint8_t type, uint16_t seq)
{
    uint8_t f[9];
    uint16_t crc;
    uint8_t cbuf[3];

    f[0] = PL_U_SYNC_H;
    f[1] = PL_U_SYNC_L;
    f[2] = 0x00;
    f[3] = 0x02;
    f[4] = type;
    f[5] = (uint8_t)(seq >> 8);
    f[6] = (uint8_t)(seq & 0xFF);

    cbuf[0] = type;
    cbuf[1] = (uint8_t)(seq >> 8);
    cbuf[2] = (uint8_t)(seq & 0xFF);
    crc = pl_crc16(cbuf, 3);
    f[7] = (uint8_t)(crc >> 8);
    f[8] = (uint8_t)(crc & 0xFF);

    usb_serial_jtag_write_bytes(f, 9, pdMS_TO_TICKS(100));
}

/* ==================== 帧处理 ==================== */

void img_upload_handle_frame(void)
{
    uint8_t b, type;
    uint16_t len, i, crc_calc, crc_rx;

    /* LEN 2B (大端) */
    if (up_read_byte(&b, 500) <= 0) {
        printf("\n[S3] upload: len timeout\n");
        return;
    }
    len = (uint16_t)(b << 8);
    if (up_read_byte(&b, 500) <= 0) {
        printf("\n[S3] upload: len timeout\n");
        return;
    }
    len |= b;
    if (len > PL_U_MAX_PAY) {
        printf("\n[S3] upload: bad len %u\n", (unsigned)len);
        return;
    }

    /* TYPE */
    if (up_read_byte(&type, 500) <= 0) {
        printf("\n[S3] upload: type timeout\n");
        return;
    }

    /* PAYLOAD */
    for (i = 0; i < len; i++) {
        if (up_read_byte(&s_up_pay[i], 500) <= 0) {
            printf("\n[S3] upload: payload timeout\n");
            return;
        }
    }

    /* CRC 2B */
    if (up_read_byte(&b, 500) <= 0) {
        printf("\n[S3] upload: crc timeout\n");
        return;
    }
    crc_rx = (uint16_t)(b << 8);
    if (up_read_byte(&b, 500) <= 0) {
        printf("\n[S3] upload: crc timeout\n");
        return;
    }
    crc_rx |= b;

    /* 校验 CRC: TYPE + PAYLOAD */
    /* 用一点小技巧: 把 type 放前面计算 */
    {
        static uint8_t cbuf[PL_U_MAX_PAY + 2];
        cbuf[0] = type;
        if (len) {
            memcpy(&cbuf[1], s_up_pay, len);
        }
        crc_calc = pl_crc16(cbuf, (size_t)(len + 1));
    }
    if (crc_calc != crc_rx) {
        printf("\n[S3] upload: CRC err (calc 0x%04X rx 0x%04X)\n", crc_calc, crc_rx);
        return;
    }

    /* ---- START ---- */
    if (type == PL_U_START) {
        if (len != 2) {
            printf("\n[S3] upload: bad START len %u\n", (unsigned)len);
            return;
        }
        s_up_len = (uint16_t)(((uint16_t)s_up_pay[0] << 8) | s_up_pay[1]);
        s_up_bytes = 0;
        s_up_in = 1;
        memset(s_upbuf, 0, sizeof(s_upbuf));
        printf("\n[S3] upload: START %u 字节\n", (unsigned)s_up_len);
        up_send_ack(PL_U_ACK, 0xFFFF);
        return;
    }

    /* ---- DATA ---- */
    if (type == PL_U_DATA) {
        if (!s_up_in) {
            printf("\n[S3] upload: DATA without START\n");
            return;
        }
        if (len < 5) {
            printf("\n[S3] upload: short DATA\n");
            return;
        }
        {
            uint16_t seq = (uint16_t)(((uint16_t)s_up_pay[0] << 8) | s_up_pay[1]);
            uint8_t clen = s_up_pay[2];
            uint32_t off = (uint32_t)seq * PL_CHUNK;

            if (clen > PL_CHUNK || len != (uint16_t)(3 + clen + 2) ||
                off + clen > sizeof(s_upbuf)) {
                printf("\n[S3] upload: bad DATA seq=%u len=%u\n", (unsigned)seq, (unsigned)clen);
                up_send_ack(PL_U_NAK, seq);
                return;
            }
            crc_calc = pl_crc16(s_up_pay, (size_t)(3 + clen));
            crc_rx = (uint16_t)(((uint16_t)s_up_pay[3 + clen] << 8) | s_up_pay[4 + clen]);
            if (crc_calc != crc_rx) {
                printf("\n[S3] upload: block CRC err seq=%u\n", (unsigned)seq);
                up_send_ack(PL_U_NAK, seq);
                return;
            }
            memcpy(&s_upbuf[off], &s_up_pay[3], clen);
            if ((uint16_t)(off + clen) > s_up_bytes) {
                s_up_bytes = (uint16_t)(off + clen);
            }
            up_send_ack(PL_U_ACK, seq);
        }
        return;
    }

    /* ---- END ---- */
    if (type == PL_U_END) {
        int r;
        if (!s_up_in) {
            printf("\n[S3] upload: END without START\n");
            return;
        }
        s_up_in = 0;

        if (s_up_bytes != PL_IMG_BYTES || s_up_len != PL_IMG_BYTES) {
            printf("\n[S3] upload: incomplete (%u/%u B), drop\n",
                   (unsigned)s_up_bytes, (unsigned)s_up_len);
            up_send_ack(PL_U_NAK, 0xFFFF);
            return;
        }

        /* 先回 ACK（告诉上位机数据传完了），再推图 */
        up_send_ack(PL_U_ACK, 0xFFFF);
        printf("\n[S3] upload: 收齐 %u B, 开始推图 (S3 -> C6 -> 节点)\n", (unsigned)s_up_bytes);

        r = pl_push_image_retry(s_upbuf, PL_IMG_BYTES, CONFIG_PL_RETRIES);
        if (r == PL_PUSH_OK) {
            printf("[S3] 完成! 节点开始刷屏 (blozi420 全刷 ~3s)\n");
        } else {
            printf("[S3] 推图失败 (err=%d)\n", r);
        }
        return;
    }

    printf("\n[S3] upload: unknown type 0x%02X\n", (unsigned)type);
}