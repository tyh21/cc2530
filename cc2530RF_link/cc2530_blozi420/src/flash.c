/**
 * @file    flash.c
 * @brief   GD25Q16C SPI Flash 底层操作
 */
#include "flash.h"

static void FLASH_Delay(void)
{
    asm("NOP");
    asm("NOP");
}

void FLASH_Init(void)
{
    P1SEL &= ~0xF0; /* P1.4 - P1.7 设为通用 IO */
    P1DIR |=  0x70; /* P1.4(CS), P1.5(SCLK), P1.6(MOSI) 输出 */
    P1DIR &= ~0x80; /* P1.7(MISO) 输入 */
    
    FLASH_CS = 1;
    FLASH_SCLK = 0;
    FLASH_MOSI = 0;
}

static uint8 FLASH_SPI(uint8 data)
{
    uint8 i;
    uint8 rx = 0;
    for (i = 0; i < 8; i++) {
        FLASH_SCLK = 0;
        if (data & 0x80) FLASH_MOSI = 1;
        else FLASH_MOSI = 0;
        data <<= 1;
        FLASH_Delay();
        FLASH_SCLK = 1;
        rx <<= 1;
        if (FLASH_MISO) rx |= 1;
        FLASH_Delay();
    }
    FLASH_SCLK = 0;
    return rx;
}

uint32 FLASH_ReadID(void)
{
    uint32 id = 0;
    FLASH_CS = 0;
    FLASH_SPI(0x9F); /* RDID 命令 */
    id |= ((uint32)FLASH_SPI(0xFF) << 16);
    id |= ((uint32)FLASH_SPI(0xFF) << 8);
    id |= FLASH_SPI(0xFF);
    FLASH_CS = 1;
    return id;
}

void FLASH_Read(uint32 addr, uint8 *buf, uint16 len)
{
    uint16 i;
    FLASH_CS = 0;
    FLASH_SPI(0x03); /* READ 命令 */
    FLASH_SPI((uint8)(addr >> 16));
    FLASH_SPI((uint8)(addr >> 8));
    FLASH_SPI((uint8)addr);
    for (i = 0; i < len; i++) {
        buf[i] = FLASH_SPI(0xFF);
    }
    FLASH_CS = 1;
}

static void FLASH_WriteEnable(void)
{
    FLASH_CS = 0;
    FLASH_SPI(0x06); /* WREN */
    FLASH_CS = 1;
}

static void FLASH_WaitBusy(void)
{
    uint16 timeout = 60000;
    uint8 sr;
    FLASH_CS = 0;
    FLASH_SPI(0x05); /* RDSR */
    do {
        sr = FLASH_SPI(0xFF);
        timeout--;
    } while ((sr & 0x01) && timeout > 0); /* 加入超时，防止死机 */
    FLASH_CS = 1;
}

void FLASH_WritePage(uint32 addr, const uint8 *buf, uint16 len)
{
    uint16 i;
    FLASH_WriteEnable();
    FLASH_CS = 0;
    FLASH_SPI(0x02); /* PP 命令 */
    FLASH_SPI((uint8)(addr >> 16));
    FLASH_SPI((uint8)(addr >> 8));
    FLASH_SPI((uint8)addr);
    for (i = 0; i < len; i++) {
        FLASH_SPI(buf[i]);
    }
    FLASH_CS = 1;
    FLASH_WaitBusy();
}

void FLASH_Write(uint32 addr, const uint8 *buf, uint16 len)
{
    uint16 page_remain = 256 - (addr % 256);
    while (len > 0) {
        if (len <= page_remain) {
            FLASH_WritePage(addr, buf, len);
            break;
        } else {
            FLASH_WritePage(addr, buf, page_remain);
            addr += page_remain;
            buf += page_remain;
            len -= page_remain;
            page_remain = 256;
        }
    }
}

void FLASH_EraseBlock64K(uint32 addr)
{
    FLASH_WriteEnable();
    FLASH_CS = 0;
    FLASH_SPI(0xD8); /* 64KB Block Erase */
    FLASH_SPI((uint8)(addr >> 16));
    FLASH_SPI((uint8)(addr >> 8));
    FLASH_SPI((uint8)addr);
    FLASH_CS = 1;
    FLASH_WaitBusy();
}

void FLASH_EraseSector(uint32 addr)
{
    FLASH_WriteEnable();
    FLASH_CS = 0;
    FLASH_SPI(0x20); /* SE 命令 */
    FLASH_SPI((uint8)(addr >> 16));
    FLASH_SPI((uint8)(addr >> 8));
    FLASH_SPI((uint8)addr);
    FLASH_CS = 1;
    FLASH_WaitBusy();
}
