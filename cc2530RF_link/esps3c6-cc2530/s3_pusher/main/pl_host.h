/**
 * @file    pl_host.h
 * @brief   S3 侧 pic_link 推图主机 —— 对应 PC 端 pic_push_420.py 的 Gateway 类
 *
 * 在 S3 <-> C6 的协议串口 (UART1) 上收发 A5 5A 帧：
 *   START -> DATA x N (逐帧停等 ACK) -> END
 */
#ifndef __PL_HOST_H__
#define __PL_HOST_H__

#include <stdint.h>
#include <stddef.h>

/* pl_push_* 返回码 */
#define PL_PUSH_OK          0
#define PL_PUSH_ERR_START  -1       /* START 无 ACK */
#define PL_PUSH_ERR_DATA   -2       /* 某块 DATA 无 ACK */
#define PL_PUSH_ERR_END    -3       /* END 无 ACK */
#define PL_PUSH_ERR_ARG    -4       /* 参数不对 */

/**
 * @brief 推一张图: START(总长) -> DATA xN -> END，逐帧停等 ACK
 *
 * 每帧超时重发 CONFIG_PL_RETRIES 次（START 用 CONFIG_PL_START_TIMEOUT_MS，
 * DATA/END 用 CONFIG_PL_ACK_TIMEOUT_MS —— 和 pic_push_420.py 一致）。
 *
 * @param img     图位流 (400x300, bit=1 黑, 行优先 MSB first)
 * @param img_len 字节数 (通常 PL_IMG_BYTES = 15000)
 * @return PL_PUSH_OK 或负的 PL_PUSH_ERR_*
 */
int pl_push_image(const uint8_t *img, size_t img_len);

/**
 * @brief 整图重传: 失败就再推一遍，最多 attempts 次
 * @return PL_PUSH_OK 或最后一次失败的错误码
 */
int pl_push_image_retry(const uint8_t *img, size_t img_len, int attempts);

#endif /* __PL_HOST_H__ */