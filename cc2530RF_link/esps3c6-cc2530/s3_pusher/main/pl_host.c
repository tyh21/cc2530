/**
 * @file    pl_host.c
 * @brief   S3 侧 pic_link 推图主机（pic_push_420.py 的 C 版）
 *
 * 和 pic_push_420.py 的 Gateway 类一一对应：
 *   Gateway._read_frame()  -> pl_read_frame(): 找 A5 5A -> LEN -> TYPE -> PAYLOAD -> CRC
 *   Gateway.send_wait()    -> pl_send_wait(): 清 RX -> 发帧 -> 等 ACK -> 超时重发 x3
 *   Gateway.push()         -> pl_push_image(): START(20s) -> DATA x157(0.5s) -> END(0.5s)
 *
 * 只操作 S3 <-> C6 的协议串口 (uart_link / UART1)。C6 回的是 PL_U_ACK 帧 (type=0x80)。
 */
#include "pl_host.h"
#include "pl_proto.h"
#include "uart_link.h"

#include <string.h>
#include <stdio.h>
#include "sdkconfig.h"
#include "esp_timer.h"

/* UART 帧接收缓冲（PAYLOAD 最大 104） */
static uint8_t s_pay[PL_U_MAX_PAY];
static uint8_t s_crcbuf[PL_U_MAX_PAY + 1];   /* CRC 计算暂存: TYPE + PAYLOAD */

/* ==================== UART 帧组装 ==================== */
/* A5 5A | LEN_H LEN_L | TYPE | PAYLOAD | CRC_H CRC_L；返回帧长 */
static size_t pl_frame_build(uint8_t type, const uint8_t *pay, size_t plen, uint8_t *out)
{
    size_t n = 0;
    uint16_t crc;

    out[n++] = PL_U_SYNC_H;
    out[n++] = PL_U_SYNC_L;
    out[n++] = (uint8_t)((plen >> 8) & 0xFF);
    out[n++] = (uint8_t)(plen & 0xFF);
    out[n++] = type;
    if (plen && pay) {
        memcpy(&out[n], pay, plen);
        n += plen;
    }

    /* CRC16-CCITT 覆盖 TYPE + PAYLOAD（不含 LEN） */
    s_crcbuf[0] = type;
    if (plen && pay) {
        memcpy(&s_crcbuf[1], pay, plen);
    }
    crc = pl_crc16(s_crcbuf, (size_t)(plen + 1));
    out[n++] = (uint8_t)(crc >> 8);
    out[n++] = (uint8_t)(crc & 0xFF);

    return n;
}

/* ==================== UART 帧接收 ==================== */
/* 在 deadline 之前读 1 字节；超时返回 0 */
static int pl_read_byte_until(uint8_t *b, int64_t deadline_us)
{
    int64_t left_ms = (deadline_us - esp_timer_get_time()) / 1000;
    if (left_ms <= 0) {
        return 0;
    }
    return uart_link_read_byte(b, (uint32_t)left_ms);
}

/**
 * 收一帧 UART: A5 5A | LEN_H LEN_L | TYPE | PAYLOAD(LEN) | CRC_H CRC_L
 * 返回 1: s_pay / *ptype / *plen 有效；返回 0: 超时或 CRC 错
 */
static int pl_read_frame(uint8_t *ptype, uint8_t *plen, uint32_t timeout_ms)
{
    int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    uint8_t b, prev = 0;
    uint16_t len, crc_calc, crc_rx, i;

    /* 同步: 找 A5 5A */
    for (;;) {
        if (!pl_read_byte_until(&b, deadline)) {
            return 0;
        }
        if (prev == PL_U_SYNC_H && b == PL_U_SYNC_L) {
            break;
        }
        prev = b;
    }

    /* LEN 2B (大端) */
    if (!pl_read_byte_until(&b, deadline)) return 0;
    len = (uint16_t)(b << 8);
    if (!pl_read_byte_until(&b, deadline)) return 0;
    len |= b;
    if (len > PL_U_MAX_PAY) return 0;      /* len==0 合法: END 是零长帧 */

    /* TYPE */
    if (!pl_read_byte_until(ptype, deadline)) return 0;

    /* PAYLOAD */
    for (i = 0; i < len; i++) {
        if (!pl_read_byte_until(&s_pay[i], deadline)) return 0;
    }

    /* CRC (覆盖 TYPE + PAYLOAD) */
    s_crcbuf[0] = *ptype;
    if (len) {
        memcpy(&s_crcbuf[1], s_pay, len);
    }
    crc_calc = pl_crc16(s_crcbuf, (size_t)(len + 1));

    if (!pl_read_byte_until(&b, deadline)) return 0;
    crc_rx = (uint16_t)(b << 8);
    if (!pl_read_byte_until(&b, deadline)) return 0;
    crc_rx |= b;

    if (crc_calc != crc_rx) return 0;

    *plen = (uint8_t)len;
    return 1;
}

/* 等 C6 的 ACK 帧（PL_U_ACK，payload = SEQ_H SEQ_L）；超时返回 0 */
static int pl_wait_ack(uint16_t *ack_seq, uint32_t timeout_ms)
{
    int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;

    for (;;) {
        int64_t left_ms = (deadline - esp_timer_get_time()) / 1000;
        uint8_t type, len;

        if (left_ms <= 0) return 0;
        if (!pl_read_frame(&type, &len, (uint32_t)left_ms)) return 0;

        if (type == PL_U_ACK && len == 2) {
            *ack_seq = (uint16_t)(((uint16_t)s_pay[0] << 8) | s_pay[1]);
            return 1;
        }
        /* 其它帧（NAK 等）忽略，继续等到超时 */
    }
}

/* 发一帧并等 ACK；超时重发 CONFIG_PL_RETRIES 次 */
static int pl_send_wait(uint8_t type, const uint8_t *pay, size_t plen,
                        uint32_t timeout_ms, uint16_t *ack_out)
{
    uint8_t frame[PL_U_MAX_PAY + 8];
    size_t n = pl_frame_build(type, pay, plen, frame);
    int attempt;

    for (attempt = 0; attempt < CONFIG_PL_RETRIES; attempt++) {
        uint16_t ack = 0;

        uart_link_flush_input();          /* 同 pic_push.py: 每次发前 reset_input_buffer */
        uart_link_write(frame, n);

        if (pl_wait_ack(&ack, timeout_ms)) {
            if (ack_out) *ack_out = ack;
            return 1;
        }
        printf("    重发... (type=0x%02X, try %d/%d)\n", type, attempt + 1, CONFIG_PL_RETRIES);
    }
    return 0;
}

/* ==================== 推图 ==================== */
int pl_push_image(const uint8_t *img, size_t img_len)
{
    uint8_t pay[PL_U_MAX_PAY];
    uint16_t ack = 0;
    uint16_t seq;
    size_t off, nchunks;

    if (img == NULL || img_len == 0 || img_len > 0xFFFF) {
        return PL_PUSH_ERR_ARG;
    }
    nchunks = (img_len + PL_CHUNK - 1) / PL_CHUNK;

    printf("[1/3] START: 总长 %u 字节, %u 块 x %uB (末块 %uB)\n",
           (unsigned)img_len, (unsigned)nchunks, (unsigned)PL_CHUNK,
           (unsigned)(img_len - (nchunks - 1) * PL_CHUNK));

    pay[0] = (uint8_t)(img_len >> 8);
    pay[1] = (uint8_t)(img_len & 0xFF);
    if (!pl_send_wait(PL_U_START, pay, 2, CONFIG_PL_START_TIMEOUT_MS, &ack)) {
        printf("[!] START 无 ACK (C6 没应答: 查 UART1 GPIO14/13、C6 是否在跑)\n");
        return PL_PUSH_ERR_START;
    }

    off = 0;
    seq = 0;
    while (off < img_len) {
        size_t n = img_len - off;
        uint16_t c;

        if (n > PL_CHUNK) n = PL_CHUNK;

        pay[0] = (uint8_t)(seq >> 8);
        pay[1] = (uint8_t)(seq & 0xFF);
        pay[2] = (uint8_t)n;
        memcpy(&pay[3], img + off, n);

        /* 块 CRC 覆盖 SEQ_H SEQ_L LEN DATA.. */
        c = pl_crc16(pay, (size_t)(3 + n));
        pay[3 + n] = (uint8_t)(c >> 8);
        pay[4 + n] = (uint8_t)(c & 0xFF);

        ack = 0;
        if (!pl_send_wait(PL_U_DATA, pay, (size_t)(3 + n + 2), CONFIG_PL_ACK_TIMEOUT_MS, &ack)) {
            printf("\n[!] DATA 块 %u 无 ACK (整图需重传)\n", (unsigned)seq);
            return PL_PUSH_ERR_DATA;
        }
        if (ack != seq) {
            printf("\n[!] DATA ACK seq=%u != 发送 seq=%u\n", (unsigned)ack, (unsigned)seq);
        }
        printf("\r[3/3] RF 转发: %u/%u 块", (unsigned)(seq + 1), (unsigned)nchunks);

        off += n;
        seq++;
    }
    printf("\n");

    if (!pl_send_wait(PL_U_END, NULL, 0, CONFIG_PL_ACK_TIMEOUT_MS, &ack)) {
        printf("[!] END 无 ACK\n");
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