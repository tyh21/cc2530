/**
 * @file    pl_gateway.c
 * @brief   pic_link 网关逻辑（CC2530 网关的 ESP32-C6 移植版）
 *
 * 和 cc2530_RF_link/cc2530_LG213/src/pl_gateway.c 保持同一套对外行为：
 *
 *   1. UART 收 START(总长 2B)             -> RF 发 PL_R_START 给节点 -> 回 ACK(0xFFFF)
 *   2. 循环收 DATA(seq,len,data,block crc) -> 校验 -> RF 发 PL_R_DATA  -> 回 ACK(seq)
 *   3. UART 收 END                        -> RF 发 PL_R_END              -> 回 ACK(0xFFFF)
 *   4. 收 PL_U_TIME(7B)                   -> RF 发 PL_R_TIME             -> 回 ACK(0xFFFF)
 *
 * 任何一步失败：本图作废，等下一个 START（PC 端超时会自动重发，逻辑同原网关）。
 * 相对原版的两点放宽（方便一套固件兼容 212x104 的 2756B 图和 400x300 的 15000B 图）：
 *   - START 的总长不再硬校验等于某个固定值，只打印；
 *   - DATA 包数不限（直到 END 为止），仅校验单包 LEN <= 96。
 *
 * 备注：原 CC2530 网关还顺带把自己那块 LG213 墨水屏刷了；C6 上没有屏，这一步去掉。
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
static uint8_t s_pay[PL_U_MAX_PAY];          /* UART 帧 PAYLOAD */
static uint8_t s_crcbuf[PL_U_MAX_PAY + 1];   /* CRC 计算暂存 (TYPE + PAYLOAD) */
static uint8_t s_rfbuf[128];                 /* RF payload: TYPE|SEQ_H|SEQ_L|LEN|DATA|CRC_H|CRC_L */
static uint8_t s_txbuf[PL_U_MAX_PAY + 8];    /* UART 回帧暂存 */

/* ==================== UART 帧读取 ==================== */
static int gw_read_byte(uint32_t tmo_ms, uint8_t *b)
{
    return uart_link_read_byte(b, tmo_ms);
}

/**
 * 收一帧 UART: A5 5A | LEN_H LEN_L | TYPE | PAYLOAD(LEN) | CRC_H CRC_L
 * 返回 1: s_pay 有效, *plen = payload 长度, *ptype = 帧类型
 * 返回 0: 超时或 CRC 错
 */
static int gw_wait_frame(uint8_t *ptype, uint8_t *plen)
{
    uint8_t b, prev = 0;
    uint16_t len, crc_calc, crc_rx;
    uint16_t i;

    /* 同步: 找 A5 5A (跨字节边界自适应) */
    for (;;) {
        if (!gw_read_byte(800, &b)) {
            return 0;
        }
        if (prev == PL_U_SYNC_H && b == PL_U_SYNC_L) {
            ESP_LOGD(TAG, "[GW] sync");
            break;
        }
        prev = b;
    }

    /* 长度 */
    if (!gw_read_byte(50, &b)) { ESP_LOGD(TAG, "[GW] tmo:len");  return 0; }
    len = (uint16_t)(b << 8);
    if (!gw_read_byte(50, &b)) { ESP_LOGD(TAG, "[GW] tmo:len");  return 0; }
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
    *plen = (uint8_t)len;
    return 1;
}

/* ==================== UART 帧发送 ==================== */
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

/* ==================== 一张图的 DATA 会话 ==================== */
static void gw_data_session(void)
{
    uint8_t type, plen;
    uint16_t seq = 0;
    uint32_t got_bytes = 0;

    for (;;) {
        if (!gw_wait_frame(&type, &plen)) {
            /* 串口超时/坏帧：原网关等同 drop */
            ESP_LOGW(TAG, "[GW] DROP, wait START");
            return;
        }

        /* ---- END ---- */
        if (type == PL_U_END) {
            if (plen != 0) {
                ESP_LOGW(TAG, "[GW] bad END len %u", (unsigned)plen);
                ESP_LOGW(TAG, "[GW] DROP, wait START");
                return;
            }
            gw_rf_send(PL_R_END, 0, NULL, 0);
            gw_send_ack(0xFFFF);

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
                     (unsigned)seq, (unsigned long)got_bytes,
                     (unsigned long)radio_stat_rx(),
                     (unsigned long)radio_stat_tx_ok(),
                     (unsigned long)radio_stat_tx_fail());
            return;
        }

        /* ---- DATA ---- */
        if (type != PL_U_DATA || plen < 5) {
            ESP_LOGW(TAG, "[GW] want DATA/END (t=0x%02X n=%u)", type, (unsigned)plen);
            ESP_LOGW(TAG, "[GW] DROP, wait START");
            vTaskDelay(pdMS_TO_TICKS(20));      /* 让上位机超时重发 */
            return;
        }

        /* payload: SEQ_H SEQ_L LEN DATA.. CRC_H CRC_L */
        uint16_t rseq = (uint16_t)(((uint16_t)s_pay[0] << 8) | s_pay[1]);
        uint8_t clen = s_pay[2];
        if (clen > PL_CHUNK || plen != (uint8_t)(3 + clen + 2) || rseq != seq) {
            ESP_LOGW(TAG, "[GW] bad DATA seq=%u (want %u) len=%u plen=%u",
                     (unsigned)rseq, (unsigned)seq, (unsigned)clen, (unsigned)plen);
            ESP_LOGW(TAG, "[GW] DROP, wait START");
            vTaskDelay(pdMS_TO_TICKS(20));
            return;
        }

        /* 块 CRC 覆盖 SEQ + LEN + DATA */
        uint16_t crc_calc = pl_crc16(s_pay, (size_t)(3 + clen));
        uint16_t crc_rx = (uint16_t)(((uint16_t)s_pay[3 + clen] << 8) | s_pay[4 + clen]);
        if (crc_calc != crc_rx) {
            ESP_LOGW(TAG, "[GW] DATA block CRC err seq=%u", (unsigned)rseq);
            ESP_LOGW(TAG, "[GW] DROP, wait START");
            vTaskDelay(pdMS_TO_TICKS(20));
            return;
        }

        /* 只把纯图数据（&s_pay[3], clen 字节）发给节点，和原网关一致 */
        gw_rf_send(PL_R_DATA, rseq, &s_pay[3], clen);
        gw_send_ack(rseq);
        ESP_LOGD(TAG, "[GW] D=%u", (unsigned)rseq);

        got_bytes += clen;
        seq++;
    }
}

/* ==================== 网关主循环 ==================== */
void pl_gateway_run(void)
{
    uint8_t type, plen;

    for (;;) {
        if (!gw_wait_frame(&type, &plen)) {
            continue;
        }

        /* ---- 校时帧：原样转发（payload 7 字节：Y_H Y_L 月 日 时 分 秒）---- */
        if (type == PL_U_TIME) {
            if (plen != PL_TIME_LEN) {
                ESP_LOGW(TAG, "[GW] bad time len %u", (unsigned)plen);
                continue;
            }
            gw_rf_send(PL_R_TIME, 0, s_pay, PL_TIME_LEN);
            gw_send_ack(0xFFFF);
            ESP_LOGI(TAG, "[GW] TIME -> nodes, ACK");
            continue;
        }

        /* ---- START ---- */
        if (type != PL_U_START || plen != 2) {
            ESP_LOGW(TAG, "[GW] want START (t=0x%02X n=%u)", type, (unsigned)plen);
            continue;
        }

        uint16_t total = (uint16_t)(((uint16_t)s_pay[0] << 8) | s_pay[1]);
        ESP_LOGI(TAG, "[GW] START total=%u", (unsigned)total);

        for (int i = 0; i < PL_N_NODES; i++) {
            s_node_fail[i] = 0;                 /* 每张图独立统计 */
        }

        gw_rf_send(PL_R_START, 0, s_pay, 2);

        /* [关键] 节点收到 START 后要先擦 4 个 Flash 扇区 (~200-400ms)，这期间它
         * 的 BasicRF 只有 1 个缓冲（rxMpdu/rxi）会被后续 DATA 帧冲掉 → 开头几块
         * 丢失 → END 校验不过（报错黑屏）。所以等节点擦完再回 UART ACK：S3 收到
         * ACK 才开始发 DATA。对应 cc2530_LG213_only420/src/pl_gateway.c 里的
         * gw_delay_ms(500)（那个版本 ACK 后延时；这里放 ACK 前，效果一样但不与
         * S3 的 0.5s DATA-ACK 超时赛跑）。 */
        vTaskDelay(pdMS_TO_TICKS(500));
        gw_send_ack(0xFFFF);

        /* ---- DATA x N -> END ---- */
        gw_data_session();
    }
}