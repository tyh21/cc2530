/**
 * @file    image_data.h
 * @brief   S3 内嵌 400x300 演示位图 (PL_DEMO_IMAGE[15000])
 *
 * 由 tools/gen_demo_image.py 自动生成，不要手改。
 * 格式: 400x300, 行优先, MSB first, bit=1 黑 (与 pic_push_420.py 的 image_to_bits 一致)
 */
#ifndef __IMAGE_DATA_H__
#define __IMAGE_DATA_H__

#include <stdint.h>

#define PL_DEMO_IMG_W    400
#define PL_DEMO_IMG_H    300
#define PL_DEMO_IMG_BYTES 15000

extern const uint8_t PL_DEMO_IMAGE[PL_DEMO_IMG_BYTES];

#endif /* __IMAGE_DATA_H__ */
