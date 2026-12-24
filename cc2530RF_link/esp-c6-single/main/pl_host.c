/**
 * @file    pl_host.c
 * @brief   单 C6 的本地推图（pic_push_420.py 的 Gateway.push() / s3_pusher pl_host.c 的单芯片版）
 *
 * 不再走串口：直接把 START / DATA / END 帧交给 pl_gateway_serve_frame()（同一颗 C6
 * 里的网关状态机 + 802.15.4 电台），等价于「原来 S3 发给 C6 的那一串 A5 5A 帧」。
 *
 * 唯一区别：DATA 帧的块 CRC 仍按原格式带上（gateway 会再校验一遍）——和串口路径同一个代码。
 */
#include "pl_host.h"
#include "pl_gateway.h"
#include "pl_proto.h"

#include <string.h>
#include <stdio.h>
#include "sdkconfig.h"

int pl_push_image(const uint8_t *img, size_t img_len)
{
    uint8_t pay[PL_U_MAX_PAY];
    uint16_t ack = 0;
    uint16_t seq = 0;
    size_t off = 0, nchunks;

    if (img == NULL || img_len == 0 || img_len > 0xFFFF) {
        return PL_PUSH_ERR_ARG;
    }
    nchunks = (img_len + PL_CHUNK - 1) / PL_CHUNK;

    printf("[1/3] START: 总长 %u 字节, %u 块 x %uB (末块 %uB)\n",
           (unsigned)img_len, (unsigned)nchunks, (unsigned)PL_CHUNK,
           (unsigned)(img_len - (nchunks - 1) * PL_CHUNK));

    /* ---- START ---- */
    pay[0] = (uint8_t)(img_len >> 8);
    pay[1] = (uint8_t)(img_len & 0xFF);
    if (!pl_gateway_serve_frame(PL_U_START, pay, 2, &ack)) {
        printf("[!] START 失败\n");
        return PL_PUSH_ERR_START;
    }

    /* ---- DATA x N ---- */
    while (off < img_len) {
        size_t n = img_len - off;
        uint16_t c;

        if (n > PL_CHUNK) n = PL_CHUNK;

        pay[0] = (uint8_t)(seq >> 8);
        pay[1] = (uint8_t)(seq & 0xFF);
        pay[2] = (uint8_t)n;
        memcpy(&pay[3], img + off, n);

        /* 块 CRC 覆盖 SEQ_H SEQ_L LEN DATA..（和串口路径一致） */
        c = pl_crc16(pay, (size_t)(3 + n));
        pay[3 + n] = (uint8_t)(c >> 8);
        pay[4 + n] = (uint8_t)(c & 0xFF);

        ack = 0xFFFF;
        if (!pl_gateway_serve_frame(PL_U_DATA, pay, (uint16_t)(3 + n + 2), &ack) || ack != seq) {
            printf("\n[!] DATA 块 %u 失败 (整图需重传)\n", (unsigned)seq);
            return PL_PUSH_ERR_DATA;
        }
        printf("\r[3/3] RF 转发: %u/%u 块", (unsigned)(seq + 1), (unsigned)nchunks);

        off += n;
        seq++;
    }
    printf("\n");

    /* ---- END ---- */
    if (!pl_gateway_serve_frame(PL_U_END, NULL, 0, &ack)) {
        printf("[!] END 失败\n");
        return PL_PUSH_ERR_END;
    }

    return PL_PUSH_OK;
}

int pl_push_image_retry(const uint8_t *img, size_t img_len, int attempts)
{
    int r = PL_PUSH_ERR_ARG;
    int i;

    for (i = 0; i < attempts; i++) {
        r = pl_push_image(img, img_len);
        if (r == PL_PUSH_OK) {
            return PL_PUSH_OK;
        }
        if (i + 1 < attempts) {
            printf("[!] 整图重传 (%d/%d)\n", i + 1, attempts);
        }
    }
    return r;
}