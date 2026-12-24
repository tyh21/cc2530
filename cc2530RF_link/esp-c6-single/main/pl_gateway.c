/**
 * @file    pl_gateway.c
 * @brief   pic_link 网关逻辑（CC2530 网关的 ESP32-C6 移植版 —— 单 C6 改造）
 *
 * 对外行为和 cc2530_RF_link/cc2530_LG213/src/pl_gateway.c 一致：
 *
 *   1. START(总长 2B)               -> RF 发 PL_R_START -> (等 CONFIG_PL_START_WAIT_MS)
                                       节点擦 Flash) -> ACK 0xFFFF
 *   2. DATA(seq,len,data,block crc) -> 校验 -> RF 发 PL_R_DATA -> ACK seq
 *   3. END                          -> RF 发 PL_R_END -> ACK 0xFFFF
 *   4. TIME(7B)                     -> RF 发 PL_R_TIME -> ACK 0xFFFF
 *
 * 单 C6 版和 esps3c6-cc2530 版的区别：
 *   - 输入不再是 UART1(S3)，而是板载 USB 串口（uart_link，默认 UART0 + CH343，可选 USB Serial/JTAG）
 *   - serve 逻辑抽成 pl_gateway_serve_frame()：串口收到的帧走它，本地自推（pl_host）也走它
 *   - 其它（RF 帧格式 / 重发 / 日志 / 统计）逐字保留
 */
#include "pl_gateway.h"
#include "pl_proto.h"
#include "uart_link.h"
#include "radio802154.h"

#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "PLGW";

/* ---------------- 目标节点地址表（Kconfig，0 = 未用） ---------------- */
#define PL_N_NODES 4
static const uint16_t s_nodes[PL_N_NODES] = {
    CONFIG_PL_NODE_ADDR_1,
    CONFIG_PL_NODE_ADDR_2,
    CONFIG_PL_NODE_ADDR_3,
    CONFIG_PL_NODE_ADDR_4,
};
static uint16_t s_node_fail[PL_N_NODES];     /* 每张图各节点送达失败计数 */

/* ---------------- 缓冲 ---------------- */
static uint8_t s_pay[PL_U_MAX_PAY];          /* 串口帧 PAYLOAD */
static uint8_t s_crcbuf[PL_U_MAX_PAY + 1];   /* CRC 计算暂存 (TYPE + PAYLOAD) */
static uint8_t s_rfbuf[128];                 /* RF payload: TYPE|SEQ_H|SEQ_L|LEN|DATA|CRC_H|CRC_L */
static uint8_t s_txbuf[PL_U_MAX_PAY + 8];    /* 串口回帧暂存 */

/* ---------------- 会话状态 ---------------- */
static uint16_t s_total;                     /* START 声明的总长 */
static uint16_t s_seq;                       /* 下一个期望的 DATA seq */
static uint32_t s_bytes;                     /* 已收到的图数据字节数 */
static uint8_t  s_in;                        /* 1 = 收图中（等 DATA/END） */

/* ---------------- 可调参数（Kconfig 默认值，运行时控制台可改） ---------------- */
static int s_pace_ms         = CONFIG_PL_CHUNK_PACE_MS;
static int s_start_wait_ms   = CONFIG_PL_START_WAIT_MS;
static int s_repeat          = CONFIG_PL_DATA_REPEAT;

void pl_gateway_set_pace_ms(int ms)       { if (ms >= 0 && ms <= 2000) s_pace_ms = ms; }
int  pl_gateway_get_pace_ms(void)         { return s_pace_ms; }
void pl_gateway_set_start_wait_ms(int ms) { if (ms >= 0 && ms <= 10000) s_start_wait_ms = ms; }
int  pl_gateway_get_start_wait_ms(void)   { return s_start_wait_ms; }
void pl_gateway_set_repeat(int n)         { if (n >= 1 && n <= 10) s_repeat = n; }
int  pl_gateway_get_repeat(void)          { return s_repeat; }

void pl_gateway_init(void)
{
    s_total = 0;
    s_seq = 0;
    s_bytes = 0;
    s_in = 0;
}

/* ==================== USB 串口帧读取 ==================== */
static int gw_read_byte(uint32_t tmo_ms, uint8_t *b)
{
    return uart_link_read_byte(b, tmo_ms);
}

/* 读一帧（调用前 0xA5 0x5A 已被 main 消费）：LEN2 | TYPE | PAYLOAD | CRC2 */
static int gw_read_frame_after_sync(uint8_t *ptype, uint16_t *plen)
{
    uint8_t b;
    uint16_t len, crc_calc, crc_rx, i;

    if (!gw_read_byte(50, &b)) { ESP_LOGD(TAG, "[GW] tmo:len"); return 0; }
    len = (uint16_t)(b << 8);
    if (!gw_read_byte(50, &b)) { ESP_LOGD(TAG, "[GW] tmo:len"); return 0; }
    len |= b;
    if (len > PL_U_MAX_PAY) {        /* len==0 合法: END 是零长帧, 勿拒! */
        ESP_LOGW(TAG, "[GW] bad len %u", (unsigned)len);
        return 0;
    }

    /* 类型 */
    if (!gw_read_byte(50, ptype)) { ESP_LOGD(TAG, "[GW] tmo:type"); return 0; }

    /* payload */
    for (i = 0; i < len; i++) {
        if (!gw_read_byte(50, &s_pay[i])) {
            ESP_LOGD(TAG, "[GW] tmo:data");
            return 0;
        }
    }

    /* CRC (覆盖 TYPE + PAYLOAD) */
    s_crcbuf[0] = *ptype;
    if (len) {
        memcpy(&s_crcbuf[1], s_pay, len);
    }
    crc_calc = pl_crc16(s_crcbuf, (size_t)(len + 1));

    if (!gw_read_byte(50, &b)) { ESP_LOGD(TAG, "[GW] tmo:crc"); return 0; }
    crc_rx = (uint16_t)(b << 8);
    if (!gw_read_byte(50, &b)) { ESP_LOGD(TAG, "[GW] tmo:crc"); return 0; }
    crc_rx |= b;

    if (crc_calc != crc_rx) {
        ESP_LOGW(TAG, "[GW] CRC err (calc 0x%04X rx 0x%04X)", crc_calc, crc_rx);
        return 0;
    }

    ESP_LOGD(TAG, "[GW] RX t=%02X n=%02X", *ptype, (unsigned)len);
    *plen = len;
    return 1;
}

/* ==================== USB 串口帧发送 ==================== */
static void gw_send_frame(uint8_t type, const uint8_t *pay, uint8_t len)
{
    uint16_t crc;
    size_t n = 0;

    s_txbuf[n++] = PL_U_SYNC_H;
    s_txbuf[n++] = PL_U_SYNC_L;
    s_txbuf[n++] = 0x00;
    s_txbuf[n++] = len;
    s_txbuf[n++] = type;
    if (len && pay) {
        memcpy(&s_txbuf[n], pay, len);
        n += len;
    }

    s_crcbuf[0] = type;
    if (len && pay) {
        memcpy(&s_crcbuf[1], pay, len);
    }
    crc = pl_crc16(s_crcbuf, (size_t)(len + 1));
    s_txbuf[n++] = (uint8_t)(crc >> 8);
    s_txbuf[n++] = (uint8_t)(crc & 0xFF);

    uart_link_write(s_txbuf, n);
}

static void gw_send_ack(uint16_t seq)
{
    uint8_t p[2];
    p[0] = (uint8_t)(seq >> 8);
    p[1] = (uint8_t)(seq & 0xFF);
    gw_send_frame(PL_U_ACK, p, 2);
}

/* ==================== RF 转发 ==================== */
/* 单节点送达：最多重发 3 次，每次要求收到 802.15.4 MAC ACK */
static bool gw_rf_send_one(unsigned idx, uint16_t addr, uint8_t plen)
{
    for (int attempt = 0; attempt < 3; attempt++) {
        if (radio_tx(addr, s_rfbuf, plen)) {
            return true;                    /* MAC ACK = 节点射频层已收到且 CRC 通过 */
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    if (idx < PL_N_NODES) {
        s_node_fail[idx]++;
    }
    ESP_LOGW(TAG, "[GW] !! node 0x%04X TX FAIL", (unsigned)addr);
    return false;
}

/* 组 RF 载荷 TYPE|SEQ_H|SEQ_L|LEN|DATA|CRC 并逐节点发送（广播式发给地址表里所有非 0 节点） */
static void gw_rf_send(uint8_t type, uint16_t seq, const uint8_t *data, uint8_t len)
{
    uint16_t crc;
    uint8_t plen = (uint8_t)(6 + len);

    s_rfbuf[0] = type;
    s_rfbuf[1] = (uint8_t)(seq >> 8);
    s_rfbuf[2] = (uint8_t)(seq & 0xFF);
    s_rfbuf[3] = len;
    if (len && data) {
        memcpy(&s_rfbuf[4], data, len);
    }
    crc = pl_crc16(s_rfbuf, (size_t)(4 + len));
    s_rfbuf[4 + len] = (uint8_t)(crc >> 8);
    s_rfbuf[5 + len] = (uint8_t)(crc & 0xFF);

    for (int i = 0; i < PL_N_NODES; i++) {
        if (s_nodes[i] == 0) {
            continue;
        }
        gw_rf_send_one((unsigned)i, s_nodes[i], plen);
    }
}

/* ==================== 帧处理（纯逻辑，串口/本地共用） ==================== */
int pl_gateway_serve_frame(uint8_t type, const uint8_t *pay, uint16_t plen, uint16_t *ack_seq)
{
    *ack_seq = 0xFFFF;

    /* ---- START（任何状态都重新开始一张图）---- */
    if (type == PL_U_START) {
        if (plen != 2) {
            ESP_LOGW(TAG, "[GW] bad START len %u", (unsigned)plen);
            return 0;
        }
        s_total = (uint16_t)(((uint16_t)pay[0] << 8) | pay[1]);
        s_seq = 0;
        s_bytes = 0;
        s_in = 1;
        ESP_LOGI(TAG, "[GW] START total=%u", (unsigned)s_total);

        for (int i = 0; i < PL_N_NODES; i++) {
            s_node_fail[i] = 0;                 /* 每张图独立统计 */
        }

        gw_rf_send(PL_R_START, 0, pay, 2);

        /* [关键] 节点收到 START 后要先擦 4 个 Flash 扇区 (~200-400ms)，这期间它
         * 的 BasicRF 只有 1 个缓冲（rxMpdu/rxi）会被后续 DATA 帧冲掉 → 开头几块
         * 丢失 → END 校验不过（报错黑屏）。所以等节点擦完再回 ACK：上位机收到
         * ACK 才开始发 DATA。对应 cc2530_LG213_only420/src/pl_gateway.c 里的
         * gw_delay_ms(500)（那个版本 ACK 后延时；这里放 ACK 前，效果一样但不与
         * 上位机的 0.5s DATA-ACK 超时赛跑）。 */
        vTaskDelay(pdMS_TO_TICKS(s_start_wait_ms));
        return 1;
    }

    /* ---- 校时帧：空闲时原样转发（会话中按原网关语义丢弃）---- */
    if (type == PL_U_TIME) {
        if (s_in) {
            ESP_LOGW(TAG, "[GW] want DATA/END (t=0x%02X n=%u)", type, (unsigned)plen);
            s_in = 0;
            vTaskDelay(pdMS_TO_TICKS(20));
            return 0;
        }
        if (plen != PL_TIME_LEN) {
            ESP_LOGW(TAG, "[GW] bad time len %u", (unsigned)plen);
            return 0;
        }
        gw_rf_send(PL_R_TIME, 0, pay, PL_TIME_LEN);
        ESP_LOGI(TAG, "[GW] TIME -> nodes, ACK");
        return 1;
    }

    if (!s_in) {
        ESP_LOGW(TAG, "[GW] want START (t=0x%02X n=%u)", type, (unsigned)plen);
        return 0;
    }

    /* ---- DATA ---- */
    if (type == PL_U_DATA) {
        if (plen < 5) {
            ESP_LOGW(TAG, "[GW] want DATA/END (t=0x%02X n=%u)", type, (unsigned)plen);
            ESP_LOGW(TAG, "[GW] DROP, wait START");
            s_in = 0;
            vTaskDelay(pdMS_TO_TICKS(20));
            return 0;
        }

        /* payload: SEQ_H SEQ_L LEN DATA.. CRC_H CRC_L */
        uint16_t rseq = (uint16_t)(((uint16_t)pay[0] << 8) | pay[1]);
        uint8_t clen = pay[2];
        if (clen > PL_CHUNK || plen != (uint16_t)(3 + clen + 2) || rseq != s_seq) {
            ESP_LOGW(TAG, "[GW] bad DATA seq=%u (want %u) len=%u plen=%u",
                     (unsigned)rseq, (unsigned)s_seq, (unsigned)clen, (unsigned)plen);
            ESP_LOGW(TAG, "[GW] DROP, wait START");
            s_in = 0;
            vTaskDelay(pdMS_TO_TICKS(20));
            return 0;
        }

        /* 块 CRC 覆盖 SEQ + LEN + DATA */
        uint16_t crc_calc = pl_crc16(pay, (size_t)(3 + clen));
        uint16_t crc_rx = (uint16_t)(((uint16_t)pay[3 + clen] << 8) | pay[4 + clen]);
        if (crc_calc != crc_rx) {
            ESP_LOGW(TAG, "[GW] DATA block CRC err seq=%u", (unsigned)rseq);
            ESP_LOGW(TAG, "[GW] DROP, wait START");
            s_in = 0;
            vTaskDelay(pdMS_TO_TICKS(20));
            return 0;
        }

        /* 只把纯图数据（pay[3], clen 字节）发给节点，和原网关一致。
         * s_repeat > 1 时把同一块盲重发多次（节点 rx_map 会去重）——用于对抗
         * 节点应用层偶发漏收（单缓冲被冲）的情况。 */
        for (int rep = 0; rep < s_repeat; rep++) {
            gw_rf_send(PL_R_DATA, rseq, &pay[3], clen);
            if (rep + 1 < s_repeat) {
                vTaskDelay(pdMS_TO_TICKS(s_pace_ms));
            }
        }
        *ack_seq = rseq;
        ESP_LOGD(TAG, "[GW] D=%u", (unsigned)rseq);

        /* 节拍：节点 CC2530 单线程，每收一包要写 Flash，射频只有 1 个接收缓冲。
         * 原来 S3->UART1->C6 路径被 115200 串口限速在 ~18ms/块（实测成功）；
         * 单 C6 本地推图 / 网页直连 USB 没有串口限速 → ~5ms/块 → 节点来不及处理、
         * 后续 DATA 把单缓冲冲掉 → END 校验失败 → 报错黑屏。这里补一个延时。 */
        vTaskDelay(pdMS_TO_TICKS(s_pace_ms));

        s_bytes += clen;
        s_seq++;
        return 1;
    }

    /* ---- END ---- */
    if (type == PL_U_END) {
        if (plen != 0) {
            ESP_LOGW(TAG, "[GW] bad END len %u", (unsigned)plen);
            ESP_LOGW(TAG, "[GW] DROP, wait START");
            s_in = 0;
            return 0;
        }
        gw_rf_send(PL_R_END, 0, NULL, 0);

        /* 每节点送达汇总（正常应该全 0 失败） */
        for (int i = 0; i < PL_N_NODES; i++) {
            if (s_nodes[i] == 0) {
                continue;
            }
            if (s_node_fail[i] != 0) {
                ESP_LOGW(TAG, "[GW] !! 0x%04X unreachable, TX fail x%u",
                         (unsigned)s_nodes[i], (unsigned)s_node_fail[i]);
            } else {
                ESP_LOGI(TAG, "[GW] 0x%04X all MAC-ACK ok", (unsigned)s_nodes[i]);
            }
        }
        ESP_LOGI(TAG, "[GW] END ok: %u chunks, %lu bytes; stat rx=%lu tx_ok=%lu tx_fail=%lu",
                 (unsigned)s_seq, (unsigned long)s_bytes,
                 (unsigned long)radio_stat_rx(),
                 (unsigned long)radio_stat_tx_ok(),
                 (unsigned long)radio_stat_tx_fail());
        s_in = 0;
        return 1;
    }

    ESP_LOGW(TAG, "[GW] want DATA/END (t=0x%02X n=%u)", type, (unsigned)plen);
    ESP_LOGW(TAG, "[GW] DROP, wait START");
    s_in = 0;
    vTaskDelay(pdMS_TO_TICKS(20));
    return 0;
}

/* ==================== USB 串口帧入口 ==================== */
void pl_gateway_handle_serial_frame(void)
{
    uint8_t type;
    uint16_t len, ack = 0xFFFF;

    if (!gw_read_frame_after_sync(&type, &len)) {
        /* 串口坏帧/超时：原 CC2530 网关在 DATA 会话里遇到就是 DROP（回等 START），
         * 这里同样把会话作废，让上位机超时后整图重传。 */
        if (s_in) {
            ESP_LOGW(TAG, "[GW] DROP, wait START");
            s_in = 0;
        }
        return;
    }
    if (pl_gateway_serve_frame(type, s_pay, len, &ack)) {
        gw_send_ack(ack);
    }
}