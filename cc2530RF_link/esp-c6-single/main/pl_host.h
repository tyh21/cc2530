/**
 * @file    pl_host.h
 * @brief   单 C6 的本地推图（内嵌演示图 / 控制台 `p` 命令）
 *
 * 对应 s3_pusher/main/pl_host.h（那时 S3 经 UART1 给 C6 发帧 → 等 C6 ACK）。
 * 单 C6 里没有 UART 这一跳：直接调同一颗 C6 里的 pl_gateway_serve_frame()。
 */
#ifndef __PL_HOST_H__
#define __PL_HOST_H__

#include <stdint.h>
#include <stddef.h>

/* pl_push_* 返回码 */
#define PL_PUSH_OK          0
#define PL_PUSH_ERR_START  -1       /* START 失败 */
#define PL_PUSH_ERR_DATA   -2       /* 某块 DATA 失败 */
#define PL_PUSH_ERR_END    -3       /* END 失败 */
#define PL_PUSH_ERR_ARG    -4       /* 参数不对 */

/**
 * @brief 推一张图: START(总长) -> DATA xN -> END（直接调网关逻辑，不发串口帧）
 *
 * @param img     图位流 (400x300, bit=1 黑, 行优先 MSB first)
 * @param img_len 字节数 (通常 PL_IMG_BYTES = 15000)
 * @return PL_PUSH_OK 或负的 PL_PUSH_ERR_*
 */
int pl_push_image(const uint8_t *img, size_t img_len);

/**
 * @brief 整图重传: 失败就再推一遍，最多 attempts 次（START 会重置网关状态）
 * @return PL_PUSH_OK 或最后一次失败的错误码
 */
int pl_push_image_retry(const uint8_t *img, size_t img_len, int attempts);

#endif /* __PL_HOST_H__ */