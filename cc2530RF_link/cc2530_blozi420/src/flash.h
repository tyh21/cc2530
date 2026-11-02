/**
 * @file    flash.h
 * @brief   GD25Q16C (2MB) SPI Flash 驱动
 *          引脚: CS=P1.4, SCLK=P1.5, MOSI=P1.6, MISO=P1.7
 */
#ifndef __FLASH_H__
#define __FLASH_H__

#include <ioCC2530.h>
#include "hal_types.h"

#define FLASH_CS    P1_4
#define FLASH_SCLK  P1_5
#define FLASH_MOSI  P1_6  /* SI */
#define FLASH_MISO  P1_7  /* SO */

void FLASH_Init(void);
uint32 FLASH_ReadID(void);

void FLASH_Read(uint32 addr, uint8 *buf, uint16 len);
void FLASH_WritePage(uint32 addr, const uint8 *buf, uint16 len); /* len <= 256 */
void FLASH_Write(uint32 addr, const uint8 *buf, uint16 len);     /* 自动跨页 */
void FLASH_EraseSector(uint32 addr);                             /* 4KB */
void FLASH_EraseBlock64K(uint32 addr);                           /* 64KB */

#endif /* __FLASH_H__ */
