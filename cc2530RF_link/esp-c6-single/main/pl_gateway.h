/**
 * @file    pl_gateway.h
 * @brief   pic_link 网关（单 C6 版，从 esps3c6-cc2530/main/pl_gateway.h 改）
 *
 * 单 C6 里网关不再是「串口被动一方」，而是一个纯函数：
 *   START/DATA/END/TIME 帧 → pl_gateway_serve_frame() → 组 802.15.4 RF 发节点
 * 两个来源都用它：
 *   - 网页经 USB 发来的 A5 5A 帧 → pl_gateway_handle_serial_frame()（读帧 + 回 ACK）
 *   - 内嵌演示图本地自推          → pl_host.c 直接调 pl_gateway_serve_frame()
 */
#ifndef __PL_GATEWAY_H__
#define __PL_GATEWAY_H__

#include <stdint.h>

/* 清状态机（上电 / 新图开始） */
void pl_gateway_init(void);

/* 运行时可调参数（调试/实验用，控制台命令 d/w/n 可改） */
void pl_gateway_set_pace_ms(int ms);      /* DATA 块间节拍 */
int  pl_gateway_get_pace_ms(void);
void pl_gateway_set_start_wait_ms(int ms); /* START 后等节点擦 Flash 的时间 */
int  pl_gateway_get_start_wait_ms(void);
void pl_gateway_set_repeat(int n);       /* 每块 DATA 盲重发的次数 (>=1) */
int  pl_gateway_get_repeat(void);

/**
 * @brief 处理一帧 PL 帧（TYPE + PAYLOAD 已解出、外层 CRC 已校验）
 *
 * @param type     PL_U_START / PL_U_DATA / PL_U_END / PL_U_TIME
 * @param pay      PAYLOAD（最大 PL_U_MAX_PAY 字节）
 * @param plen     PAYLOAD 长度
 * @param ack_seq  出参：要回给上位机的 ACK seq（START/END/TIME = 0xFFFF；DATA = seq）
 * @return 1 = 已处理（应回 ACK）；0 = 丢弃（不回 ACK，等上位机超时重发/整图重传）
 */
int pl_gateway_serve_frame(uint8_t type, const uint8_t *pay, uint16_t plen, uint16_t *ack_seq);

/**
 * @brief USB 串口收一帧并处理 + 回 ACK
 *
 * 调用前 0xA5 0x5A 同步字节已由 main 消费；本函数读 LEN/TYPE/PAYLOAD/CRC，
 * 校验通过后调 pl_gateway_serve_frame()，成功则回 A5 5A 帧的 ACK。
 */
void pl_gateway_handle_serial_frame(void);

#endif /* __PL_GATEWAY_H__ */