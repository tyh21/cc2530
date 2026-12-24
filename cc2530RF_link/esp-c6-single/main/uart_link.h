/**
 * @file    uart_link.h
 * @brief   单 C6 的控制台 / 收图字节通道（默认 UART0，接板载 USB-UART CH343）
 *
 * 对应 esps3c6-cc2530 / s3_pusher 里的 uart_link（原来 UART1 走 S3），
 * 单 C6 没有 S3：
 *   - 默认 CONFIG_PL_LINK_UART0：UART0 (TX=GPIO16, RX=GPIO17)，接 ESP32-C6-DevKitC-1
 *     的 CH343 USB-UART 口（COM 口，VID 1A86:55D3），printf 与收图共用这一个口。
 *   - 可选 CONFIG_PL_LINK_USBJTAG：芯片自带 USB Serial/JTAG（VID 303A:1001）。
 */
#ifndef __UART_LINK_H__
#define __UART_LINK_H__

#include <stdint.h>
#include <stddef.h>

/* 安装驱动 + 让 printf 的 VFS 也走它（输出 + 读输入同一路） */
void uart_link_init(void);

/* 读 1 字节，timeout_ms 内没读到返回 0，读到返回 1 */
int uart_link_read_byte(uint8_t *b, uint32_t timeout_ms);

/* 发缓冲（写进驱动队列） */
void uart_link_write(const uint8_t *data, size_t len);

#endif /* __UART_LINK_H__ */