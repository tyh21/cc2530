/**
 * @file    uart_link.c
 * @brief   S3 <-> C6 协议串口实现（ESP-IDF uart driver, UART_NUM_1）
 *
 * NanoAP 板内已连好（与 C6 固件 uart_link.c 的 UART1 对接）：
 *   S3 GPIO14 (TX) -> C6 GPIO2 (C6 UART1 RX)
 *   S3 GPIO13 (RX) <- C6 GPIO3 (C6 UART1 TX)
 *
 * 注意：S3 的 GPIO11/12（UART2）接的是 C6 的 UART0 调试串口（日志/烧录），
 *      别和这里混用（C6 日志转发在 main.c 里单独开）。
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

    ESP_LOGI(TAG, "UART%d ready: %d 8N1, TX=GPIO%d -> C6, RX=GPIO%d <- C6",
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

void uart_link_flush_input(void)
{
    uart_flush_input(PL_UART_PORT);
}