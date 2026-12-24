/**
 * @file    uart_link.h
 * @brief   S3 <-> C6 协议串口（UART1，默认 115200 8N1，TX=GPIO3 RX=GPIO2）
 */
#ifndef __UART_LINK_H__
#define __UART_LINK_H__

#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"

void uart_link_init(void);

/* 读 1 字节，timeout_ms 内没读到返回 0 */
int uart_link_read_byte(uint8_t *b, uint32_t timeout_ms);

/* 发缓冲（阻塞直到写进驱动队列） */
esp_err_t uart_link_write(const uint8_t *data, size_t len);

#endif /* __UART_LINK_H__ */