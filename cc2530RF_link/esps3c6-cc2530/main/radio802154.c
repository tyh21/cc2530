/**
 * @file    radio802154.c
 * @brief   ESP32-C6 IEEE 802.15.4 电台层实现
 *
 * 和 CC2530 BasicRF 对齐的几个关键点（别改）：
 *   - FCF = 0x8861，低字节在前 → 帧里字节 0x61, 0x88：
 *       data frame / ACK request=1 / PAN ID compression=1 /
 *       Frame version=0 (802.15.4-2003) / 目的+源都是 short address
 *   - PAN ID / 短地址在空口上是小端字节序（802.15.4 标准；CC2530 上
 *     的 UINT16_HTON 在 little-endian 下是空宏，所以 BasicRF 也是小端）
 *   - 帧里只有一个 PAN ID（压缩），后面跟 dst short、src short
 *   - (源地址 = 本机短地址 PL_ADDR_GATEWAY，目的地址 = 节点地址)
 *   - 发送后等 802.15.4 硬件 ACK：C6 这边由 esp_ieee802154 自动处理
 *     （AR=1 且 auto_ack_rx 打开时进入 RX_ACK 状态等 ACK；超时 → transmit_failed）
 *   - 接收侧：CC2530 节点不发数据帧，收到的是 ACK 帧（driver 内部处理）；
 *     receive_done 只做计数，仍要调 esp_ieee802154_receive_handle_done() 归还缓冲。
 */
#include "radio802154.h"
#include "pl_proto.h"

#include <string.h>
#include "esp_ieee802154.h"
#include "esp_mac.h"
#include "esp_log.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "RF";

#define RF_MHR_LEN      9                       /* FCF(2) + DSN(1) + PAN(2) + DST(2) + SRC(2) */
#define RF_MAX_PSDU     127                     /* 802.15.4 max PHY payload (含 FCS) */
#define RF_MAX_PAYLOAD  (RF_MAX_PSDU - 2 - RF_MHR_LEN) /* 116，减 2 字节 FCS */

#define RF_TX_TIMEOUT_MS 1000                   /* 内部 ACK 超时 200ms，这里给足余量 */

static uint8_t s_tx_frame[RF_MAX_PSDU + 1];     /* [0]=len, 后面是 MHR + payload */
static uint8_t s_tx_seq;

static SemaphoreHandle_t s_tx_done_sem;
static volatile bool s_tx_ack_ok;
static volatile bool s_tx_failed;
static volatile int s_last_tx_err;

static volatile uint32_t s_stat_rx;
static volatile uint32_t s_stat_tx_ok;
static volatile uint32_t s_stat_tx_fail;

/* 回调可能在 ISR 里（正常完成）也可能在任务上下文里（发送被延后直接判失败） */
static inline void tx_notify_caller(void)
{
    if (xPortInIsrContext()) {
        BaseType_t woken = pdFALSE;
        xSemaphoreGiveFromISR(s_tx_done_sem, &woken);
        if (woken) {
            portYIELD_FROM_ISR(woken);
        }
    } else {
        xSemaphoreGive(s_tx_done_sem);
    }
}

/* ---------------- esp_ieee802154 回调（ISR 上下文，不要打 ESP_LOG） ---------------- */

void esp_ieee802154_transmit_done(const uint8_t *frame, const uint8_t *ack,
                                  esp_ieee802154_frame_info_t *ack_frame_info)
{
    (void)frame;
    (void)ack_frame_info;
    s_tx_ack_ok = (ack != NULL);
    if (ack != NULL) {
        /* 归还 ACK 帧缓冲（driver 要求） */
        esp_ieee802154_receive_handle_done(ack);
    }
    tx_notify_caller();
}

void esp_ieee802154_transmit_failed(const uint8_t *frame, esp_ieee802154_tx_error_t error)
{
    (void)frame;
    s_tx_ack_ok = false;
    s_tx_failed = true;
    s_last_tx_err = (int)error;
    tx_notify_caller();
}

void esp_ieee802154_receive_done(uint8_t *frame, esp_ieee802154_frame_info_t *frame_info)
{
    (void)frame_info;
    s_stat_rx++;
    /* 处理完必须归还缓冲，否则收包缓冲会被占满 */
    esp_ieee802154_receive_handle_done(frame);
}

/* ---------------- 初始化 ---------------- */

void radio_init(void)
{
    s_tx_done_sem = xSemaphoreCreateBinary();
    configASSERT(s_tx_done_sem != NULL);

    ESP_ERROR_CHECK(esp_ieee802154_enable());

    /* 信道 / PAN / 短地址：必须和 CC2530 节点侧 basicRfCfg_t 完全一致 */
    ESP_ERROR_CHECK(esp_ieee802154_set_channel(PL_CHANNEL));
    ESP_ERROR_CHECK(esp_ieee802154_set_panid(PL_PAN_ID));
    ESP_ERROR_CHECK(esp_ieee802154_set_short_address(PL_ADDR_GATEWAY));

    /* 扩展地址用芯片出厂 MAC（IDF 要求反序字节） */
    uint8_t mac[8];
    uint8_t ext_rev[8];
    esp_read_mac(mac, ESP_MAC_IEEE802154);
    for (int i = 0; i < 8; i++) {
        ext_rev[7 - i] = mac[i];
    }
    ESP_ERROR_CHECK(esp_ieee802154_set_extended_address(ext_rev));

    ESP_ERROR_CHECK(esp_ieee802154_set_coordinator(false));
    /* 关键：关闭混杂模式 → 打开硬件地址过滤 + 自动 ACK（auto_ack_tx / auto_ack_rx） */
    ESP_ERROR_CHECK(esp_ieee802154_set_promiscuous(false));
    ESP_ERROR_CHECK(esp_ieee802154_set_rx_when_idle(true));

    esp_ieee802154_set_txpower(CONFIG_PL_TX_POWER_DBM);

    /* 进入接收状态（之后 rx_when_idle 会一直收） */
    ESP_ERROR_CHECK(esp_ieee802154_receive());

    ESP_LOGI(TAG, "802.15.4 ready: ch=%d pan=0x%04X short=0x%04X txpwr=%d dBm",
             (int)esp_ieee802154_get_channel(),
             (unsigned)esp_ieee802154_get_panid(),
             (unsigned)esp_ieee802154_get_short_address(),
             (int)esp_ieee802154_get_txpower());
}

/* ---------------- 发送 ---------------- */

bool radio_tx(uint16_t dst_short, const uint8_t *payload, size_t len)
{
    if (payload == NULL || len > RF_MAX_PAYLOAD) {
        ESP_LOGW(TAG, "payload invalid: len=%u", (unsigned)len);
        s_stat_tx_fail++;
        return false;
    }

    uint8_t *f = s_tx_frame;

    /* ESP32-C6 的 802.15.4 硬件把 frame[0] 当「PSDU 长度，含 2 字节 FCS」
     * （官方 esp-rs 驱动：buf[0] = PSDU length including the 2-byte FCS；
     *   OpenThread 的 PSDU 长度也含 FCS）。FCS 由硬件计算，但长度里要留 2 字节。
     * 帧布局: [0]=len(含FCS) [1..9]=MHR [10..9+len]=payload [10+len..11+len]=FCS
     * 注意 FCS 起点是 10+len（含长度字节），不是 9+len（否则会清零 payload 最后一字节）。 */
    uint16_t fcs_pos = (uint16_t)(RF_MHR_LEN + 1 + len);   /* = 10 + len */
    if (fcs_pos + 2 > RF_MAX_PSDU) {
        ESP_LOGW(TAG, "frame too long: tx frame %u > %u", (unsigned)(fcs_pos + 2), (unsigned)RF_MAX_PSDU);
        s_stat_tx_fail++;
        return false;
    }
    f[0] = (uint8_t)(RF_MHR_LEN + len + 2);      /* PSDU len = MHR + payload + FCS(2, 硬件算) */
    f[1] = 0x61;                                 /* FCF LSB: data | AR=1 | PAN压缩 */
    f[2] = 0x88;                                 /* FCF MSB: ver0 | dst short | src short */
    f[3] = s_tx_seq;                             /* DSN */
    f[4] = (uint8_t)(PL_PAN_ID & 0xFF);          /* PAN ID, 小端 */
    f[5] = (uint8_t)(PL_PAN_ID >> 8);
    f[6] = (uint8_t)(dst_short & 0xFF);          /* dst short, 小端 */
    f[7] = (uint8_t)(dst_short >> 8);
    f[8] = (uint8_t)(PL_ADDR_GATEWAY & 0xFF);    /* src short = 本机（原 CC2530 网关地址） */
    f[9] = (uint8_t)(PL_ADDR_GATEWAY >> 8);
    memcpy(&f[10], payload, len);
    f[fcs_pos]      = 0;                         /* FCS 占位 2 字节（硬件会算出真值填上） */
    f[fcs_pos + 1]  = 0;

    s_tx_ack_ok = false;
    s_tx_failed = false;
    s_last_tx_err = 0;
    (void)xSemaphoreTake(s_tx_done_sem, 0);      /* 清掉上次残留的信号 */

    /* 第二个参数 cca=false：不做 CCA，直接发（和 CC2530 网关的停等重发配合更可预期） */
    esp_err_t err = esp_ieee802154_transmit(f, false);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_ieee802154_transmit: %s", esp_err_to_name(err));
        s_stat_tx_fail++;
        return false;
    }

    if (xSemaphoreTake(s_tx_done_sem, pdMS_TO_TICKS(RF_TX_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGW(TAG, "TX to 0x%04X: no done callback in %d ms", (unsigned)dst_short, RF_TX_TIMEOUT_MS);
        s_stat_tx_fail++;
        return false;
    }

    if (!s_tx_ack_ok) {
        ESP_LOGD(TAG, "no MAC ACK from 0x%04X (err=%d)", (unsigned)dst_short, s_last_tx_err);
        s_stat_tx_fail++;
        return false;
    }

    s_tx_seq++;
    s_stat_tx_ok++;
    return true;
}

/* ---------------- 统计 ---------------- */

uint32_t radio_stat_rx(void)      { return s_stat_rx; }
uint32_t radio_stat_tx_ok(void)   { return s_stat_tx_ok; }
uint32_t radio_stat_tx_fail(void) { return s_stat_tx_fail; }