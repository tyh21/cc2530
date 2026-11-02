/**
 * @file    pl_node.c
 * @brief   pic_link 节点角色实现 (blozi 213, CC2530F256)
 *
 * RAM 策略: 不保存原图 (2756B), 收一包流式变换一包, 只留面板帧缓冲
 *   blozi213: 屏 = 2.13 寸 HINK-E0213A20 (104x212), 帧缓冲 2756B (13B x 212 行)
 *   该布局与系统统一图源 212x104 完全一致 -> 直映射, 不居中不缩放
 *   (旧版按 290 板 4736B 帧缓冲 + 居中嵌入 +42/+12, 与 213 屏不符, 已废)
 *
 * 流程:
 *   START -> 复位计数/位图 + 帧缓冲清白 (纯 RAM, 快, 不阻塞 RF)
 *   DATA  -> CRC 校验 -> 位图去重 -> pl_frame_write_213(seq*96, ...) -> 计数
 *   END   -> 2756B 且 29 块位图全 1 且无坏包: EPD_Init + 全刷显示 + 深睡
 *            否则: 报错可视化 (黑底+白格刻度: 顶行=已收块数, 二行=坏包数)
 *
 * 显示完成进深睡省电, 下一张图 START 后会重新 init
 */
#include <ioCC2530.h>
#include "pl_node.h"
#include "basic_rf.h"
#include "epd2in13.h"
#include "flash.h"

void pl_node_run(void)
{
    static __xdata uint8 rfbuf[110];
    static uint8 rx_map[PL_MAP_BYTES];
    uint8  state = 0;           /* 0=空闲, 1=收图中 */
    uint16 rx_bytes = 0;
    uint8  bad = 0;
    uint16 seq;
    uint8  len, n;
    uint8  i;

    for (;;) {
        if (!basicRfPacketIsReady())
            continue;

        n = basicRfReceive((uint8 *)rfbuf, 110, NULL);
        if (n < 6)
            continue;

        /* 整包 CRC 校验 (TYPE..DATA, 末 2 字节为 CRC) */
        if (pl_crc16((const uint8 *)rfbuf, (uint16)(n - 2)) !=
            (uint16)((uint16)rfbuf[n - 2] << 8 | rfbuf[n - 1])) {
            bad++;
            continue;
        }

        len = rfbuf[3];
        if (n != (uint8)(6 + len))
            continue;                       /* 长度不符, 丢弃 */
        seq = (uint16)((uint16)rfbuf[1] << 8 | rfbuf[2]);

        switch (rfbuf[0]) {
        case PL_R_START:
            state    = 1;
            rx_bytes = 0;
            bad      = 0;
            for (i = 0; i < PL_MAP_BYTES; i++) rx_map[i] = 0;
            P0_0 = 0; /* 亮红灯：正在接收数据 */
            
            /* 4 个 4KB 扇区擦除，覆盖 15000 字节 (约 180ms，比 64KB 块略快) */
            FLASH_EraseSector(0x0000);
            FLASH_EraseSector(0x1000);
            FLASH_EraseSector(0x2000);
            FLASH_EraseSector(0x3000);
            break;

        case PL_R_DATA:
            if (!state || seq >= PL_N_CHUNKS)
                break;
            if (rx_map[seq >> 3] & (1 << (seq & 7))) /* 重复包去重 */
                break;
            rx_map[seq >> 3] |= (1 << (seq & 7));
            
            /* 直接把收到的图像数据写进 Flash (跨页写已封装) */
            FLASH_Write((uint32)seq * PL_CHUNK, &rfbuf[4], len);
            rx_bytes += len;
            break;

        case PL_R_END:
            if (!state)
                break;
            state = 0;
            P0_0 = 1; /* 熄灭红灯 */
            
            /* 检查是不是全收了 (157 块 = 19 个满 0xFF 字节 + 1 个 0x1F) */
            {
                uint8 all_ok = 1;
                for (i = 0; i < PL_MAP_BYTES - 1; i++) {
                    if (rx_map[i] != 0xFF) { all_ok = 0; break; }
                }
                if (all_ok) {
                    uint8 mask = (1 << (PL_N_CHUNKS % 8)) - 1; /* 157%8 = 5, mask = 0x1F */
                    if ((rx_map[PL_MAP_BYTES - 1] & mask) != mask) all_ok = 0;
                }
                
                if (rx_bytes == PL_IMG_BYTES && bad == 0 && all_ok) {
                    uint16 j;
                    P0_2 = 0; /* 亮绿灯：数据全对，开始刷屏 */
                    EPD_Init();                         /* 深睡后需重新上电 init */
                    
                    /* 从 Flash 流式读出并刷屏 */
                    EPD_StreamBegin();
                    {
                        static __xdata uint8 tmp[128];
                        uint32 addr = 0;
                        uint16 total = PL_IMG_BYTES;
                        while (total > 0) {
                            uint8 batch = (total > 128) ? 128 : total;
                            FLASH_Read(addr, tmp, batch);
                            for (j = 0; j < batch; j++) {
                                EPD_StreamWrite(tmp[j]);
                            }
                            addr += batch;
                            total -= batch;
                        }
                    }
                    EPD_StreamEnd();
                    EPD_Sleep();
                    P0_2 = 1; /* 熄灭绿灯，刷屏完成 */
                } else {
                /* 收到错误, 亮蓝灯提示 */
                P0_1 = 0; 
                EPD_Init();
                EPD_Fill(0x00); 
                EPD_Sleep();
                P0_1 = 1; 
                }
            }
            break;

        default:
            break;
        }
    }
}
