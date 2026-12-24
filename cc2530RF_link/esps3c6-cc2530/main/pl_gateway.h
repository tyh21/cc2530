/**
 * @file    pl_gateway.h
 * @brief   pic_link 网关右侧抛出接口（端口移植：cc2530_RF_link/cc2530_LG213/src/pl_gateway.c）
 */
#ifndef __PL_GATEWAY_H__
#define __PL_GATEWAY_H__

/* UART 收帧 -> RF 转发给 CC2530 节点 -> 回 UART ACK；永不返回 */
void pl_gateway_run(void);

#endif /* __PL_GATEWAY_H__ */