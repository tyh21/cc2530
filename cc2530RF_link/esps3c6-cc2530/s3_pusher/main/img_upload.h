/**
 * @file    img_upload.h
 * @brief   USB 串口 (USB Serial/JTAG) 收图：上位机(HTML) -> S3 -> 推图到 C6
 *
 * 协议与 S3<->C6 的 A5 5A 帧完全相同（pic_push_420.py 同款）：
 *   A5 5A | LEN16 | TYPE | PAYLOAD | CRC16(TYPE+PAYLOAD)
 *   START (0x01): PAYLOAD = 总长 2B 大端 (=15000)
 *   DATA  (0x02): PAYLOAD = SEQ_H SEQ_L LEN DATA.. CRC_H CRC_L (块 CRC 覆盖 SEQ+LEN+DATA)
 *   END   (0x03): PAYLOAD 空
 * S3 回 ACK: A5 5A 00 02 80 SEQ_H SEQ_L CRC_H CRC_L
 */
#ifndef __IMG_UPLOAD_H__
#define __IMG_UPLOAD_H__

/**
 * @brief 处理一帧（调用前已由调用者消费掉 sync 两字节 0xA5 0x5A）
 *        从 USB Serial/JTAG 读余下字节；收到 END 且完整后调用 pl_push_image 推图
 */
void img_upload_handle_frame(void);

#endif /* __IMG_UPLOAD_H__ */