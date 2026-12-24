/**
 * @file    uart_link.c
 * @brief   单 C6 的控制台 / 收图字节通道（UART0 或 USB Serial/JTAG，二选一，Kconfig 配）
 *
 * 默认 UART0：TX=GPIO16、RX=GPIO17，正好是 ESP32-C6-DevKitC-1 上 CH343 USB-UART
 * 转出来的 COM 口（VID 1A86:55D3），也是 ESP-IDF 的默认控制台口，printf 直接走这里。
 * 若板子插的是 "USB Serial/JTAG" 口，在 menuconfig 里选 PL_LINK_USBJTAG 即可。
 */
#include "uart_link.h"
#include "sdkconfig.h"

#include <stdint.h>

#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "esp_err.h"

#if CONFIG_PL_LINK_USBJTAG
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#endif

#define LINK_RX_BUF  2048
#define LINK_TX_BUF  1024

#define LINK_UART    UART_NUM_0
#define LINK_UART_TX 16                 /* C6 UART0 TX -> CH343 RX（IDF 默认） */
#define LINK_UART_RX 17                 /* C6 UART0 RX <- CH343 TX（IDF 默认） */

void uart_link_init(void)
{
#if CONFIG_PL_LINK_USBJTAG
    usb_serial_jtag_driver_config_t cfg = {
        .tx_buffer_size = 2048,
        .rx_buffer_size = 512,
    };
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&cfg));
    usb_serial_jtag_vfs_use_driver();
#else
    const uart_config_t cfg = {
        .baud_rate  = 115200,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_driver_install(LINK_UART, LINK_RX_BUF, LINK_TX_BUF, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(LINK_UART, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(LINK_UART, LINK_UART_TX, LINK_UART_RX,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
#endif
}

int uart_link_read_byte(uint8_t *b, uint32_t timeout_ms)
{
#if CONFIG_PL_LINK_USBJTAG
    int r = usb_serial_jtag_read_bytes(b, 1, pdMS_TO_TICKS(timeout_ms));
    return (r == 1) ? 1 : 0;
#else
    int r = uart_read_bytes(LINK_UART, b, 1, pdMS_TO_TICKS(timeout_ms));
    return (r == 1) ? 1 : 0;
#endif
}

void uart_link_write(const uint8_t *data, size_t len)
{
    if (data == NULL || len == 0) {
        return;
    }
#if CONFIG_PL_LINK_USBJTAG
    usb_serial_jtag_write_bytes(data, len, pdMS_TO_TICKS(100));
#else
    uart_write_bytes(LINK_UART, (const char *)data, len);
#endif
}