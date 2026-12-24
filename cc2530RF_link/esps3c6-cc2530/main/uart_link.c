/**
 * @file    uart_link.c
 * @brief   S3 <-> C6 协议串口实现（ESP-IDF uart driver, UART_NUM_1）
 *
 * 注意：C6 的 UART0（GPIO16=TX / GPIO17=RX）是 IDF 默认日志控制台，
 *       在 NanoAP 板上接到 S3 的调试串口（S3 RX=GPIO12 ← C6 GPIO16，S3 TX=GPIO11 → C6 GPIO17），
 *       ESP_LOG 会走那边。
 *       这里用的 UART1（默认 GPIO3=TX / GPIO2=RX）才是板内的协议串口，
 *       接 S3 的 GPIO14/13。
 */
#include "uart_link.h"
#include "sdkconfig.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"

static const char *TAG = "UART";

#define PL_UART_PORT    UART_NUM_1
#define PL_UART_RX_BUF  2048
#define PL_UART_TX_BUF  1024

void uart_link_init(void)
{
    const uart_config_t cfg = {
        .baud_rate  = CONFIG_PL_UART_BAUD,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    ESP_ERROR_CHECK(uart_driver_install(PL_UART_PORT, PL_UART_RX_BUF, PL_UART_TX_BUF, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(PL_UART_PORT, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(PL_UART_PORT,
                                 CONFIG_PL_UART_TX_GPIO,
                                 CONFIG_PL_UART_RX_GPIO,
                                 UART_PIN_NO_CHANGE,
                                 UART_PIN_NO_CHANGE));
    uart_flush_input(PL_UART_PORT);

    ESP_LOGI(TAG, "UART%d ready: %d 8N1, TX=GPIO%d RX=GPIO%d",
             (int)PL_UART_PORT, (int)CONFIG_PL_UART_BAUD,
             (int)CONFIG_PL_UART_TX_GPIO, (int)CONFIG_PL_UART_RX_GPIO);
}

int uart_link_read_byte(uint8_t *b, uint32_t timeout_ms)
{
    int n = uart_read_bytes(PL_UART_PORT, b, 1, pdMS_TO_TICKS(timeout_ms));
    return (n == 1) ? 1 : 0;
}

esp_err_t uart_link_write(const uint8_t *data, size_t len)
{
    int n = uart_write_bytes(PL_UART_PORT, (const char *)data, len);
    return (n == (int)len) ? ESP_OK : ESP_FAIL;
}