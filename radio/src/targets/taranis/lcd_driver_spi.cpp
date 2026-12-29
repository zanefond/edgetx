/*
 * Copyright (C) EdgeTX
 *
 * Based on code named
 *   opentx - https://github.com/opentx/opentx
 *   th9x - http://code.google.com/p/th9x
 *   er9x - http://code.google.com/p/er9x
 *   gruvin9x - http://code.google.com/p/gruvin9x
 *
 * License GPLv2: http://www.gnu.org/licenses/gpl-2.0.html
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 */

#include "hal/gpio.h"
#include "stm32_gpio.h"
#include "stm32_spi.h"
#include "stm32_dma.h"

#include "board.h"
#include "debug.h"
#include "lcd.h"

#include "hal/abnormal_reboot.h"
#include "timers_driver.h"

#if !defined(BOOT)
  #include "edgetx.h"
  #if defined(ST7701_S3_LCD)
    #include <string.h>
    #include <math.h>
    #include "sdcard.h"
    #include "st7701_s3_protocol.h"
    #include "hal/adc_driver.h"
    #include "hal/switch_driver.h"
    #include "hal/usb_driver.h"
    #include "hal/trainer_driver.h"
    #include "input_mapping.h"
    #include "switches.h"
    #include "curves.h"
    #if defined(LUA)
      #include "lua/lua_states.h"
    #endif
  #endif
#endif

#if defined(OLED_SCREEN)
  #define LCD_CONTRAST_OFFSET            0
#elif defined(RADIO_FAMILY_JUMPER_T12) || defined(MANUFACTURER_RADIOMASTER) || defined(RADIO_COMMANDO8) || defined(RADIO_TPRO) || defined(RADIO_T12MAX) || defined(RADIO_V14LCD)
  #define LCD_CONTRAST_OFFSET            -10
#else
  #define LCD_CONTRAST_OFFSET            160
#endif
#define RESET_WAIT_DELAY_MS            300 // Wait time after LCD reset before first command
#define WAIT_FOR_DMA_END()             do { } while (lcd_busy)

#define LCD_NCS_HIGH()  gpio_set(LCD_NCS_GPIO)
#define LCD_NCS_LOW()   gpio_clear(LCD_NCS_GPIO)

#define LCD_A0_HIGH()   gpio_set(LCD_A0_GPIO)
#define LCD_A0_LOW()    gpio_clear(LCD_A0_GPIO)

#define LCD_RST_HIGH()  gpio_set(LCD_RST_GPIO)
#define LCD_RST_LOW()   gpio_clear(LCD_RST_GPIO)

bool lcdInitFinished = false;
void lcdInitFinish();

void lcdWriteCommand(uint8_t byte)
{
  LCD_A0_LOW();
  LCD_NCS_LOW();
  while ((SPI3->SR & SPI_SR_TXE) == 0) {
    // Wait
  }
  (void)SPI3->DR; // Clear receive
  LCD_SPI->DR = byte;
  while ((SPI3->SR & SPI_SR_RXNE) == 0) {
    // Wait
  }
  LCD_NCS_HIGH();
}

void lcdHardwareInit()
{
  stm32_spi_enable_clock(LCD_SPI);
  gpio_init_af(LCD_MOSI_GPIO, LCD_GPIO_AF, GPIO_PIN_SPEED_HIGH);
  gpio_init_af(LCD_CLK_GPIO, LCD_GPIO_AF, GPIO_PIN_SPEED_HIGH);

  // APB1 clock / 2 = 133nS per clock
  LCD_SPI->CR1 = 0; // Clear any mode error
  LCD_SPI->CR1 = SPI_CR1_SSM | SPI_CR1_SSI | SPI_CR1_CPOL | SPI_CR1_CPHA | LCD_SPI_PRESCALER;
  LCD_SPI->CR2 = 0;
  LCD_SPI->CR1 |= SPI_CR1_MSTR;	// Make sure in case SSM/SSI needed to be set first
  LCD_SPI->CR1 |= SPI_CR1_SPE;

  gpio_init(LCD_NCS_GPIO, GPIO_OUT, GPIO_PIN_SPEED_MEDIUM);
  LCD_NCS_HIGH();

  gpio_init(LCD_RST_GPIO, GPIO_OUT, GPIO_PIN_SPEED_MEDIUM);
  gpio_init(LCD_A0_GPIO, GPIO_OUT, GPIO_PIN_SPEED_HIGH);

  stm32_dma_enable_clock(LCD_DMA);
  LCD_DMA_Stream->CR &= ~DMA_SxCR_EN; // Disable DMA
  LCD_DMA->HIFCR = LCD_DMA_FLAGS; // Write ones to clear bits
  LCD_DMA_Stream->CR =  DMA_SxCR_PL_0 | DMA_SxCR_MINC | DMA_SxCR_DIR_0;
  LCD_DMA_Stream->PAR = (uint32_t)&LCD_SPI->DR;
#if LCD_W == 128
  LCD_DMA_Stream->NDTR = LCD_W;
#else
  LCD_DMA_Stream->M0AR = (uint32_t)displayBuf;
  LCD_DMA_Stream->NDTR = LCD_W*LCD_H/8*4;
#endif
  LCD_DMA_Stream->FCR = 0x05; // DMA_SxFCR_DMDIS | DMA_SxFCR_FTH_0;

  NVIC_SetPriority(LCD_DMA_Stream_IRQn, 7);
  NVIC_EnableIRQ(LCD_DMA_Stream_IRQn);

#if defined(OLED_VCC_CS)
  gpio_init(OLED_VCC_CS, GPIO_OUT, GPIO_PIN_SPEED_LOW);

  // Coming from bootloader or EM, screen is already on
  if (WAS_RESET_BY_WATCHDOG_OR_SOFTWARE())
    gpio_set(OLED_VCC_CS);
#endif
}

#if defined(SSD1309_LCD)
void lcdColumnSet(unsigned char column)
{
  lcdWriteCommand(0x10|(column >> 4));
  lcdWriteCommand(0x00|(column & 0x0f));
}

void lcdPageSet(unsigned char page)
{
  lcdWriteCommand(0xb0 + page);
}

// GDDRAM powers up random. Display ON at full contrast would show it until
// the first refresh, so blank it first.
static void lcdClearRam()
{
  for (uint8_t page = 0; page < LCD_H / 8; page++) {
    lcdPageSet(page);
    lcdColumnSet(0);
    LCD_A0_HIGH();
    LCD_NCS_LOW();
    for (uint8_t col = 0; col < LCD_W; col++) {
      while ((LCD_SPI->SR & SPI_SR_TXE) == 0) {
        // Wait
      }
      LCD_SPI->DR = 0;
    }
    while (LCD_SPI->SR & SPI_SR_BSY) {
      // Wait
    }
    (void)LCD_SPI->DR;
    (void)LCD_SPI->SR;
    LCD_NCS_HIGH();
  }
}
#endif

#if LCD_W == 128
void lcdStart()
{
#if defined(SSD1309_LCD)
   lcdWriteCommand(0xD5);  // Set Display Clock Divide Ratio / OSC Frequency
   lcdWriteCommand(0x80);  // Display Clock Divide Ratio / OSC Frequency
   lcdWriteCommand(0xA8);  // Set Multiplex Ratio
   lcdWriteCommand(0x3F);  // Multiplex Ratio for 128x64 (LCD_HEIGHT - 1)
   lcdWriteCommand(0xD3);  // Set Display Offset
   lcdWriteCommand(0x00);  // Display Offset (0)
   lcdWriteCommand(0x40);  // Set Display Start Line (0)
   lcdWriteCommand(0x8D);  // Set Charge Pump
   lcdWriteCommand(0x10);  // Charge Pump (0x10 External, 0x14 Internal DC/DC)
   lcdWriteCommand(0xA1);  // Set Segment Re-Map (Reversed)
   lcdWriteCommand(0xC8);  // Set Com Output Scan Direction (Reversed)
   lcdWriteCommand(0xDA);  // Set COM Hardware Configuration
   lcdWriteCommand(0x12);  // COM Hardware Configuration
   lcdWriteCommand(0xD9);  // Set Pre-Charge Period
   lcdWriteCommand(0x4F);  // Set Pre-Charge Period (A[7:4]:Phase 2, A[3:0]:Phase 1)
   lcdWriteCommand(0xDB);  // Set VCOMH Deselect Level
   lcdWriteCommand(0x20);  // VCOMH Deselect Level (0x00 ~ 0.65 x VCC, 0x10 ~ 0.71 x VCC, 0x20 ~ 0.77 x VCC, 0x30 ~ 0.83 x VCC)
   lcdWriteCommand(0xA4);  // Disable Entire Display On
   lcdWriteCommand(0xA6);  // Set Normal Display (not inverted)
   lcdWriteCommand(0x2E);  // Deactivate scroll
#if defined(OLED_VCC_CS)
   delay_ms(100);
   gpio_set(OLED_VCC_CS);
#endif
#else
#if defined(LCD_VERTICAL_INVERT)
  // T12 and TX12 have the screen inverted.
    lcdWriteCommand(0xe2); // (14) Soft reset
#if defined(LCD_HORIZONTAL_INVERT)
    lcdWriteCommand(0xa1); // Set seg
#else
    lcdWriteCommand(0xa0); // Set seg
#endif
    lcdWriteCommand(0xc8); // Set com
    lcdWriteCommand(0xf8); // Set booster
    lcdWriteCommand(0x00); // 5x
    lcdWriteCommand(0xa3); // Set bias=1/6
    lcdWriteCommand(0x22); // Set internal rb/ra=5.0
    lcdWriteCommand(0x2f); // All built-in power circuits on
    lcdWriteCommand(0x24); // Power control set
    lcdWriteCommand(0x81); // Set contrast
    lcdWriteCommand(0x0A); // Set Vop
    lcdWriteCommand(0xa6); // Set display mode
#else
  #if defined(RADIO_V14LCD)
    lcdWriteCommand(0xe2); // (14) Soft reset
    lcdWriteCommand(0xa1); // Set seg
    lcdWriteCommand(0xc0);  // Set com
    lcdWriteCommand(0xf8);  // Set booster
    lcdWriteCommand(0x00);  // 5x
    lcdWriteCommand(0xa2); // Set bias=1/6
    lcdWriteCommand(0x26);  // Set internal rb/ra=5.0
    lcdWriteCommand(0x2f);  // All built-in power circuits on
    lcdWriteCommand(0x81);  // Set contrast
    lcdWriteCommand(0x1F);  // Set Vop
    lcdWriteCommand(0xa6);  // Set display mode
  #else
    lcdWriteCommand(0xe2); // (14) Soft reset
    lcdWriteCommand(0xa1); // Set seg
    lcdWriteCommand(0xc0); // Set com
    lcdWriteCommand(0xf8); // Set booster
    lcdWriteCommand(0x00); // 5x
    lcdWriteCommand(0xa3); // Set bias=1/6
    lcdWriteCommand(0x22); // Set internal rb/ra=5.0
    lcdWriteCommand(0x2f); // All built-in power circuits on
    lcdWriteCommand(0x81); // Set contrast
    lcdWriteCommand(0x36); // Set Vop
    lcdWriteCommand(0xa6); // Set display mode
  #endif
#endif
#if defined(BOOT)
  lcdSetRefVolt(LCD_CONTRAST_DEFAULT);
#else
  lcdSetRefVolt(g_eeGeneral.contrast);
#endif
#endif
}
#else
void lcdStart()
{
  lcdWriteCommand(0x2F); // Internal pump control
  delay_ms(20);
  lcdWriteCommand(0x24); // Temperature compensation
  lcdWriteCommand(0xE9); // Set bias=1/10
  lcdWriteCommand(0x81); // Set Vop
#if defined(BOOT)
  lcdWriteCommand(LCD_CONTRAST_OFFSET + LCD_CONTRAST_DEFAULT);
#else
  lcdWriteCommand(LCD_CONTRAST_OFFSET + g_eeGeneral.contrast);
#endif
  lcdWriteCommand(0xA2); // Set line rate: 28KLPS
  lcdWriteCommand(0x28); // Set panel loading
  lcdWriteCommand(0x40); // Scroll line LSB
  lcdWriteCommand(0x50); // Scroll line MSB
  lcdWriteCommand(0x89); // RAM address control
  lcdWriteCommand(0xC0); // LCD mapping control
  lcdWriteCommand(0x04); // MX=0, MY=1
  lcdWriteCommand(0xD0); // Display pattern = 16-SCALE GRAY
  lcdWriteCommand(0xF1); // Set COM end
  lcdWriteCommand(0x3F); // 64

  lcdWriteCommand(0xF8); // Set Window Program Disable.

  lcdWriteCommand(0xF5); // Start row address of RAM program window. PAGE1
  lcdWriteCommand(0x00);
  lcdWriteCommand(0xF7); // End row address of RAM program window. PAGE32
  lcdWriteCommand(0x1F);
  lcdWriteCommand(0xF4); // Start column address of RAM program window.
  lcdWriteCommand(0x00);
  lcdWriteCommand(0xF6); // End column address of RAM program window. SEG212
  lcdWriteCommand(0xD3);
}

void lcdWriteAddress(uint8_t x, uint8_t y)
{
  lcdWriteCommand(x & 0x0Fu); // Set Column Address LSB CA[3:0]
  lcdWriteCommand((x >> 4u) | 0x10u); // Set Column Address MSB CA[7:4]

  lcdWriteCommand((y & 0x0Fu) | 0x60u); // Set Row Address LSB RA [3:0]
  lcdWriteCommand(((y >> 4u) & 0x0Fu) | 0x70u); // Set Row Address MSB RA [7:4]
}
#endif

volatile bool lcd_busy;

#if defined(ST7701_S3_LCD) && !defined(BOOT)
// Reserve tail room for UI_STATE (20B) + UI_CHANNELS (166B) + THEME (3B) + BACKLIGHT (3B)
#define X9S3_TAIL_RESERVE 240
static uint8_t x9s3Buf[X9S3_HDR_LEN + X9S3_MAX_PAYLOAD];
static uint16_t x9s3PayloadLen = 0;

// ---- IEEE 802.3 CRC32（与 ESP32-S3 esp_rom_crc32_le 完全逐位一致）----
static uint32_t st7701s3Crc32Step(uint32_t crc, const uint8_t * data, size_t len)
{
  crc = ~crc;
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (int b = 0; b < 8; b++) {
      crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
    }
  }
  return ~crc;
}

static uint16_t st7701s3RdLe16(const uint8_t * p)
{
  return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t st7701s3RdLe32(const uint8_t * p)
{
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
         ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void st7701s3NormBmpName(const char * src, char out[12])
{
  memset(out, 0, 12);
  if (!src) return;
  size_t j = 0;
  for (size_t i = 0; i < LEN_BITMAP_NAME && src[i] != '\0' && j < 11; i++) {
    char c = src[i];
    if (c == '.') break;
    if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    out[j++] = c;
  }
  while (j > 0 && out[j - 1] == ' ') out[--j] = '\0';
}

// ---- UTF-8 长中文模型名表（可选 SD 卡 /MODELS/cn_names.txt，不改动原版 YAML/EEPROM 结构）----
// 文件格式（UTF-8）：每行 `模型序号(1..60)=中文名` 或 `原英文名=中文名`，最长 23 字节（约 7~8 个汉字）
#define X9S3_CN_ALIAS_MAX 24
struct X9S3CnAlias {
  char key[13];
  char val[24];
};
static bool        s_cnNamesLoaded = false;
static char        s_cnBySlot[MAX_MODELS][24];
static X9S3CnAlias s_cnAliases[X9S3_CN_ALIAS_MAX];
static uint8_t     s_cnAliasCount = 0;

static void st7701s3LoadCnNamesOnce()
{
  if (s_cnNamesLoaded || !sdMounted()) return;
  s_cnNamesLoaded = true;
  memset(s_cnBySlot, 0, sizeof(s_cnBySlot));
  memset(s_cnAliases, 0, sizeof(s_cnAliases));
  s_cnAliasCount = 0;

  FIL f;
  if (f_open(&f, MODELS_PATH "/cn_names.txt", FA_OPEN_EXISTING | FA_READ) != FR_OK) {
    return;
  }

  char line[64];
  size_t lpos = 0;
  bool firstLine = true;
  uint8_t rbuf[128];
  UINT br = 0;
  while (f_read(&f, rbuf, sizeof(rbuf), &br) == FR_OK && br > 0) {
    for (UINT i = 0; i < br; i++) {
      char ch = (char)rbuf[i];
      if (ch == '\r' || ch == '\n') {
        line[lpos] = '\0';
        char * p = line;
        if (firstLine && lpos >= 3 &&
            (uint8_t)p[0] == 0xEF && (uint8_t)p[1] == 0xBB && (uint8_t)p[2] == 0xBF) {
          p += 3;
        }
        firstLine = false;
        while (*p == ' ' || *p == '\t') p++;
        if (*p != '\0' && *p != '#') {
          char * eq = strchr(p, '=');
          if (eq && eq > p) {
            *eq = '\0';
            char * key = p;
            char * ke = eq - 1;
            while (ke > key && (*ke == ' ' || *ke == '\t')) *ke-- = '\0';
            char * val = eq + 1;
            while (*val == ' ' || *val == '\t') val++;
            size_t vlen = strlen(val);
            while (vlen > 0 && (val[vlen - 1] == ' ' || val[vlen - 1] == '\t')) val[--vlen] = '\0';
            if (vlen > 0) {
              // 纯数字视为 1-based 模型槽号
              bool allDigit = true;
              unsigned slotNum = 0;
              for (char * k = key; *k; k++) {
                if (*k < '0' || *k > '9') { allDigit = false; break; }
                slotNum = slotNum * 10u + (unsigned)(*k - '0');
              }
              if (allDigit && slotNum >= 1 && slotNum <= MAX_MODELS) {
                strncpy(s_cnBySlot[slotNum - 1], val, 23);
                s_cnBySlot[slotNum - 1][23] = '\0';
              } else if (s_cnAliasCount < X9S3_CN_ALIAS_MAX) {
                strncpy(s_cnAliases[s_cnAliasCount].key, key, 12);
                s_cnAliases[s_cnAliasCount].key[12] = '\0';
                strncpy(s_cnAliases[s_cnAliasCount].val, val, 23);
                s_cnAliases[s_cnAliasCount].val[23] = '\0';
                s_cnAliasCount++;
              }
            }
          }
        }
        lpos = 0;
      } else if (lpos + 1 < sizeof(line)) {
        line[lpos++] = ch;
      }
    }
  }
  // 处理文件末尾无换行符的最后一行
  if (lpos > 0) {
    line[lpos] = '\0';
    char * p = line;
    if (firstLine && lpos >= 3 &&
        (uint8_t)p[0] == 0xEF && (uint8_t)p[1] == 0xBB && (uint8_t)p[2] == 0xBF) {
      p += 3;
    }
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '\0' && *p != '#') {
      char * eq = strchr(p, '=');
      if (eq && eq > p) {
        *eq = '\0';
        char * key = p;
        char * ke = eq - 1;
        while (ke > key && (*ke == ' ' || *ke == '\t')) *ke-- = '\0';
        char * val = eq + 1;
        while (*val == ' ' || *val == '\t') val++;
        size_t vlen = strlen(val);
        while (vlen > 0 && (val[vlen - 1] == ' ' || val[vlen - 1] == '\t')) val[--vlen] = '\0';
        if (vlen > 0) {
          bool allDigit = true;
          unsigned slotNum = 0;
          for (char * k = key; *k; k++) {
            if (*k < '0' || *k > '9') { allDigit = false; break; }
            slotNum = slotNum * 10u + (unsigned)(*k - '0');
          }
          if (allDigit && slotNum >= 1 && slotNum <= MAX_MODELS) {
            strncpy(s_cnBySlot[slotNum - 1], val, 23);
            s_cnBySlot[slotNum - 1][23] = '\0';
          } else if (s_cnAliasCount < X9S3_CN_ALIAS_MAX) {
            strncpy(s_cnAliases[s_cnAliasCount].key, key, 12);
            s_cnAliases[s_cnAliasCount].key[12] = '\0';
            strncpy(s_cnAliases[s_cnAliasCount].val, val, 23);
            s_cnAliases[s_cnAliasCount].val[23] = '\0';
            s_cnAliasCount++;
          }
        }
      }
    }
  }
  f_close(&f);
}

const char * st7701s3GetCnModelName(uint8_t modelId, const char * asciiName)
{
  st7701s3LoadCnNamesOnce();
  if (modelId < MAX_MODELS && s_cnBySlot[modelId][0] != '\0') {
    return s_cnBySlot[modelId];
  }
  if (asciiName && asciiName[0] != '\0' && s_cnAliasCount > 0) {
    char tmp[LEN_MODEL_NAME + 1];
    size_t n = 0;
    while (n < LEN_MODEL_NAME && asciiName[n] != '\0') { tmp[n] = asciiName[n]; n++; }
    while (n > 0 && tmp[n - 1] == ' ') n--;
    tmp[n] = '\0';
    for (uint8_t i = 0; i < s_cnAliasCount; i++) {
      if (strcmp(s_cnAliases[i].key, tmp) == 0) {
        return s_cnAliases[i].val;
      }
    }
  }
  return nullptr;
}

// ---- SD 卡模型彩图增量同步状态机（配合 ESP32 512KB Flash 持久化缓存：首传一次，以后开机 0 传输）----
#define X9S3_CACHE_MANIFEST_PATH  BITMAPS_PATH "/.s3cache"
#define X9S3_CACHE_MAGIC          0x53334331u // "S3C1"
#define X9S3_CACHE_MAX_ENTRIES    64
#define X9S3_BMP_ROW_BUF_MAX      3072        // 支持最大 1024px 宽 24-bit 真彩 BMP

struct __attribute__((packed)) X9S3CacheEntry {
  char     name[12];
  uint32_t crc32;
};

struct __attribute__((packed)) X9S3CacheFile {
  uint32_t       magic;
  uint32_t       count;
  X9S3CacheEntry entries[X9S3_CACHE_MAX_ENTRIES];
};

static bool          s_cacheLoaded = false;
static X9S3CacheFile s_cacheFile;

static char     s_curBmpName[12];
static uint32_t s_curBmpCrc = 0;

static bool     s_imgSyncActive = false;
static char     s_imgSyncPath[32];
static uint32_t s_imgSyncFileCrc = 0;
static uint32_t s_imgSyncDataOff = 0;
static uint32_t s_imgSyncRowStride = 0;
static uint16_t s_imgSyncSrcW = 0;
static uint16_t s_imgSyncSrcH = 0;
static uint16_t s_imgSyncBpp = 0;
static uint32_t s_imgSyncComp = 0;
static bool     s_imgSyncTopDown = false;
static uint16_t s_imgSyncPal[256];
static uint8_t  s_imgSyncRow = 0;       // 0..72
static uint32_t s_imgSyncPixCrc = 0;
static uint8_t  s_bmpRowBuf[X9S3_BMP_ROW_BUF_MAX];

static void st7701s3LoadCacheManifest()
{
  if (s_cacheLoaded || !sdMounted()) return;
  s_cacheLoaded = true;
  memset(&s_cacheFile, 0, sizeof(s_cacheFile));
  s_cacheFile.magic = X9S3_CACHE_MAGIC;

  FIL f;
  if (f_open(&f, X9S3_CACHE_MANIFEST_PATH, FA_OPEN_EXISTING | FA_READ) != FR_OK) {
    return;
  }
  UINT br = 0;
  if (f_read(&f, &s_cacheFile, sizeof(s_cacheFile), &br) != FR_OK ||
      br < 8 || s_cacheFile.magic != X9S3_CACHE_MAGIC ||
      s_cacheFile.count > X9S3_CACHE_MAX_ENTRIES) {
    memset(&s_cacheFile, 0, sizeof(s_cacheFile));
    s_cacheFile.magic = X9S3_CACHE_MAGIC;
  }
  f_close(&f);
}

static bool st7701s3CacheContains(const char * name, uint32_t crc)
{
  st7701s3LoadCacheManifest();
  for (uint32_t i = 0; i < s_cacheFile.count; i++) {
    if (strcmp(s_cacheFile.entries[i].name, name) == 0 &&
        s_cacheFile.entries[i].crc32 == crc) {
      return true;
    }
  }
  return false;
}

static void st7701s3CacheRecord(const char * name, uint32_t crc)
{
  if (!sdMounted() || !name || name[0] == '\0') return;
  st7701s3LoadCacheManifest();
  bool found = false;
  for (uint32_t i = 0; i < s_cacheFile.count; i++) {
    if (strcmp(s_cacheFile.entries[i].name, name) == 0) {
      s_cacheFile.entries[i].crc32 = crc;
      found = true;
      break;
    }
  }
  if (!found) {
    uint32_t idx = (s_cacheFile.count < X9S3_CACHE_MAX_ENTRIES) ? s_cacheFile.count++ : (X9S3_CACHE_MAX_ENTRIES - 1);
    memset(s_cacheFile.entries[idx].name, 0, 12);
    strncpy(s_cacheFile.entries[idx].name, name, 11);
    s_cacheFile.entries[idx].crc32 = crc;
  }
  FIL f;
  if (f_open(&f, X9S3_CACHE_MANIFEST_PATH, FA_CREATE_ALWAYS | FA_WRITE) == FR_OK) {
    UINT bw = 0;
    uint32_t sz = 8u + s_cacheFile.count * (uint32_t)sizeof(X9S3CacheEntry);
    f_write(&f, &s_cacheFile, sz, &bw);
    f_close(&f);
  }
}

void st7701s3NotifyModelBitmap(const char * bitmapName)
{
  char norm[12];
  st7701s3NormBmpName(bitmapName, norm);
  s_imgSyncActive = false;
  memcpy(s_curBmpName, norm, 12);
  s_curBmpCrc = 0;

  if (norm[0] == '\0' || !sdMounted()) {
    return;
  }

  char path[32];
  size_t plen = strlen(BITMAPS_PATH);
  memcpy(path, BITMAPS_PATH, plen);
  path[plen++] = '/';
  size_t nlen = strlen(norm);
  memcpy(path + plen, norm, nlen);
  plen += nlen;
  memcpy(path + plen, BMP_EXT, sizeof(BMP_EXT));

  FIL f;
  if (f_open(&f, path, FA_OPEN_EXISTING | FA_READ) != FR_OK) {
    return;
  }

  uint8_t hdr[54];
  UINT br = 0;
  if (f_read(&f, hdr, sizeof(hdr), &br) != FR_OK || br < 54 || hdr[0] != 'B' || hdr[1] != 'M') {
    f_close(&f);
    return;
  }

  uint32_t dataOff = st7701s3RdLe32(hdr + 10);
  uint32_t ihSize  = st7701s3RdLe32(hdr + 14);
  int32_t  sw      = (int32_t)st7701s3RdLe32(hdr + 18);
  int32_t  sh      = (int32_t)st7701s3RdLe32(hdr + 22);
  uint16_t bpp     = st7701s3RdLe16(hdr + 28);
  uint32_t comp    = st7701s3RdLe32(hdr + 30);
  bool topDown     = (sh < 0);
  if (topDown) sh = -sh;

  if (ihSize < 40 || sw <= 0 || sh <= 0 || sw > 1024 || sh > 1024 ||
      !(bpp == 4 || bpp == 8 || bpp == 16 || bpp == 24 || bpp == 32) ||
      !(comp == 0 || (comp == 3 && bpp == 16))) {
    f_close(&f);
    return;
  }

  uint32_t rowStride = ((((uint32_t)sw * bpp) + 31u) / 32u) * 4u;
  if (rowStride == 0 || rowStride > sizeof(s_bmpRowBuf)) {
    f_close(&f);
    return;
  }

  // 快速计算原文件 CRC32（决定是否已在 ESP32 片内 Flash 缓存过）
  uint32_t fileCrc = st7701s3Crc32Step(0, hdr, br);
  uint8_t cbuf[512];
  while (f_read(&f, cbuf, sizeof(cbuf), &br) == FR_OK && br > 0) {
    fileCrc = st7701s3Crc32Step(fileCrc, cbuf, br);
  }
  if (fileCrc == 0) fileCrc = 1;
  s_curBmpCrc = fileCrc;

  if (st7701s3CacheContains(norm, fileCrc)) {
    // 命中已同步清单：ESP32 片内 Flash 已有该图，零 SPI 传输、零延迟！
    f_close(&f);
    return;
  }

  // 首次遇到新图或改过的图：读取调色板（若 4/8bpp）并启动非阻塞后台 9 帧同步
  if (bpp == 4 || bpp == 8) {
    uint32_t palOff = 14u + ihSize;
    uint32_t palCnt = (bpp == 4) ? 16u : 256u;
    if (palOff + palCnt * 4u > dataOff && dataOff > palOff) {
      palCnt = (dataOff - palOff) / 4u;
    }
    memset(s_imgSyncPal, 0, sizeof(s_imgSyncPal));
    if (f_lseek(&f, palOff) == FR_OK) {
      for (uint32_t i = 0; i < palCnt && i < 256u; i++) {
        uint8_t pe[4];
        if (f_read(&f, pe, 4, &br) != FR_OK || br < 4) break;
        s_imgSyncPal[i] = (uint16_t)(((pe[2] >> 3) << 11) | ((pe[1] >> 2) << 5) | (pe[0] >> 3));
      }
    }
  }
  f_close(&f);

  strncpy(s_imgSyncPath, path, sizeof(s_imgSyncPath) - 1);
  s_imgSyncPath[sizeof(s_imgSyncPath) - 1] = '\0';
  s_imgSyncFileCrc   = fileCrc;
  s_imgSyncDataOff   = dataOff;
  s_imgSyncRowStride = rowStride;
  s_imgSyncSrcW      = (uint16_t)sw;
  s_imgSyncSrcH      = (uint16_t)sh;
  s_imgSyncBpp       = bpp;
  s_imgSyncComp      = comp;
  s_imgSyncTopDown   = topDown;
  s_imgSyncRow       = 0;
  s_imgSyncPixCrc    = 0;
  s_imgSyncActive    = true;
}

static uint16_t st7701s3SampleBmpPixel(const uint8_t * row, uint32_t sx)
{
  if (s_imgSyncBpp == 24) {
    const uint8_t * p = row + sx * 3u;
    return (uint16_t)(((p[2] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[0] >> 3));
  } else if (s_imgSyncBpp == 32) {
    const uint8_t * p = row + sx * 4u;
    return (uint16_t)(((p[2] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[0] >> 3));
  } else if (s_imgSyncBpp == 16) {
    uint16_t v = st7701s3RdLe16(row + sx * 2u);
    if (s_imgSyncComp == 3) return v; // RGB565
    // RGB555 -> RGB565
    uint16_t r5 = (v >> 10) & 0x1Fu;
    uint16_t g5 = (v >> 5) & 0x1Fu;
    uint16_t b5 = v & 0x1Fu;
    return (uint16_t)((r5 << 11) | (g5 << 6) | b5);
  } else if (s_imgSyncBpp == 8) {
    return s_imgSyncPal[row[sx]];
  } else {
    uint8_t b = row[sx >> 1];
    uint8_t idx = (sx & 1u) ? (b & 0x0Fu) : (b >> 4);
    return s_imgSyncPal[idx];
  }
}

// 每帧最多后台传输 8 行 (1920 B)，9 帧 (~180 ms) 传完即落盘 ESP32 Flash，之后永久零传输
static void st7701s3PumpImgSync()
{
  if (!s_imgSyncActive || !sdMounted()) return;
  // 留足空间避免挤占本帧正常 UI 叠层（仅在剩余容量 >= 2100 B 时发片）
  if (x9s3PayloadLen + 2100 > X9S3_MAX_PAYLOAD - X9S3_TAIL_RESERVE) return;

  FIL f;
  if (f_open(&f, s_imgSyncPath, FA_OPEN_EXISTING | FA_READ) != FR_OK) {
    s_imgSyncActive = false;
    return;
  }

  if (s_imgSyncRow == 0) {
    x9s3_img_begin_t ib;
    memset(&ib, 0, sizeof(ib));
    memcpy(ib.name, s_curBmpName, 12);
    ib.crc32      = s_imgSyncFileCrc;
    ib.width      = X9S3_IMG_W;
    ib.height     = X9S3_IMG_H;
    ib.fmt        = X9S3_IMG_FMT_RGB565;
    ib.data_bytes = X9S3_IMG_PIX_BYTES;
    uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
    dst[0] = X9S3_REC_IMG_BEGIN;
    dst[1] = (uint8_t)sizeof(ib);
    memcpy(dst + 2, &ib, sizeof(ib));
    x9s3PayloadLen += (uint16_t)(2 + sizeof(ib));
  }

  // 等比居中裁切 (5:3 cover fit)，绝不拉伸变形
  uint32_t sw = s_imgSyncSrcW, sh = s_imgSyncSrcH;
  uint32_t cropW = sw, cropH = sh, cropX0 = 0, cropY0 = 0;
  if (sw * X9S3_IMG_H >= sh * X9S3_IMG_W) {
    cropW = (sh * X9S3_IMG_W) / X9S3_IMG_H;
    if (cropW < 1) cropW = 1;
    cropX0 = (sw - cropW) / 2u;
  } else {
    cropH = (sw * X9S3_IMG_H) / X9S3_IMG_W;
    if (cropH < 1) cropH = 1;
    cropY0 = (sh - cropH) / 2u;
  }

  int32_t lastSy = -1;
  uint8_t linePix[X9S3_IMG_W * 2];
  for (int step = 0; step < 8 && s_imgSyncRow < X9S3_IMG_H; step++, s_imgSyncRow++) {
    uint32_t sy = cropY0 + ((uint32_t)s_imgSyncRow * cropH + cropH / 2u) / X9S3_IMG_H;
    if (sy >= sh) sy = sh - 1u;
    if ((int32_t)sy != lastSy) {
      uint32_t fileRow = s_imgSyncTopDown ? sy : (sh - 1u - sy);
      uint32_t foff = s_imgSyncDataOff + fileRow * s_imgSyncRowStride;
      UINT br = 0;
      if (f_lseek(&f, foff) != FR_OK || f_read(&f, s_bmpRowBuf, s_imgSyncRowStride, &br) != FR_OK ||
          br < s_imgSyncRowStride) {
        f_close(&f);
        s_imgSyncActive = false;
        return;
      }
      lastSy = (int32_t)sy;
    }

    for (uint32_t dx = 0; dx < X9S3_IMG_W; dx++) {
      uint32_t sx = cropX0 + (dx * cropW + cropW / 2u) / X9S3_IMG_W;
      if (sx >= sw) sx = sw - 1u;
      uint16_t c = st7701s3SampleBmpPixel(s_bmpRowBuf, sx);
      linePix[dx * 2u]     = (uint8_t)(c & 0xFFu);
      linePix[dx * 2u + 1] = (uint8_t)(c >> 8);
    }

    s_imgSyncPixCrc = st7701s3Crc32Step(s_imgSyncPixCrc, linePix, sizeof(linePix));

    // 每行恰好 240 B，单条 X9S3_REC_IMG_CHUNK (rlen = 4 + 240 = 244 <= 255)
    uint32_t off = (uint32_t)s_imgSyncRow * sizeof(linePix);
    uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
    dst[0] = X9S3_REC_IMG_CHUNK;
    dst[1] = (uint8_t)(4u + sizeof(linePix));
    dst[2] = (uint8_t)(off & 0xFFu);
    dst[3] = (uint8_t)((off >> 8) & 0xFFu);
    dst[4] = (uint8_t)((off >> 16) & 0xFFu);
    dst[5] = (uint8_t)((off >> 24) & 0xFFu);
    memcpy(dst + 6, linePix, sizeof(linePix));
    x9s3PayloadLen += (uint16_t)(2u + 4u + sizeof(linePix));
  }
  f_close(&f);

  if (s_imgSyncRow >= X9S3_IMG_H) {
    x9s3_img_end_t ie;
    ie.crc32      = s_imgSyncPixCrc;
    ie.data_bytes = X9S3_IMG_PIX_BYTES;
    uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
    dst[0] = X9S3_REC_IMG_END;
    dst[1] = (uint8_t)sizeof(ie);
    memcpy(dst + 2, &ie, sizeof(ie));
    x9s3PayloadLen += (uint16_t)(2 + sizeof(ie));
    s_imgSyncActive = false;
    st7701s3CacheRecord(s_curBmpName, s_imgSyncFileCrc);
  }
}

static void st7701s3QueueModelMeta()
{
  const uint16_t recBytes = (uint16_t)(2 + sizeof(x9s3_model_meta_t));
  if (x9s3PayloadLen + recBytes > X9S3_MAX_PAYLOAD - 6) return;

  if (s_curBmpName[0] == '\0' && g_model.header.bitmap[0] != '\0' && sdMounted()) {
    st7701s3NotifyModelBitmap(g_model.header.bitmap);
  }

  x9s3_model_meta_t meta;
  memset(&meta, 0, sizeof(meta));
  memcpy(meta.bitmap_name, s_curBmpName, sizeof(meta.bitmap_name));
  meta.bitmap_crc32 = s_curBmpCrc;

  const char * cn = st7701s3GetCnModelName(g_eeGeneral.currModel, g_model.header.name);
  if (cn && cn[0] != '\0') {
    strncpy(meta.model_utf8, cn, sizeof(meta.model_utf8) - 1);
  } else {
    size_t n = 0;
    while (n < LEN_MODEL_NAME && n < sizeof(meta.model_utf8) - 1 && g_model.header.name[n] != '\0') {
      meta.model_utf8[n] = g_model.header.name[n];
      n++;
    }
  }

  uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
  dst[0] = X9S3_REC_MODEL_META;
  dst[1] = (uint8_t)sizeof(meta);
  memcpy(dst + 2, &meta, sizeof(meta));
  x9s3PayloadLen += recBytes;
}

static void st7701s3SpiSendByte(uint8_t byte)
{
  while ((LCD_SPI->SR & SPI_SR_TXE) == 0) {
  }
  (void)LCD_SPI->DR;
  LCD_SPI->DR = byte;
  while ((LCD_SPI->SR & SPI_SR_RXNE) == 0) {
  }
  (void)LCD_SPI->DR;
}

static uint8_t st7701s3GetBacklightPercent()
{
#if defined(PCBX9DP)
  if (!isBacklightEnabled()) {
    return 0;
  }
  uint32_t sum = BACKLIGHT_TIMER->CCR4 + BACKLIGHT_TIMER->CCR2;
  return (sum > 100) ? 100 : (uint8_t)sum;
#else
  return isBacklightEnabled() ? 100 : 0;
#endif
}

uint8_t st7701s3GetThemeId()
{
  uint8_t c = g_eeGeneral.contrast;
  if (c >= LCD_CONTRAST_MIN && c < LCD_CONTRAST_MIN + X9S3_THEME_COUNT) {
    return (uint8_t)(c - LCD_CONTRAST_MIN);
  }
  // 兼容旧版 7 槽位 contrast 存档自动迁移到 3 套纯彩屏主题 (0=Default, 1=DarkBlue, 2=Dark)
  if (c == LCD_CONTRAST_MIN + 6) return 1;
  if (c == LCD_CONTRAST_MIN + 3) return 2;
  return 0;
}

static bool s_mapViewThisFrame = false;

void st7701s3ResetFrame()
{
  uint8_t * pay = x9s3Buf + X9S3_HDR_LEN;
  pay[0] = X9S3_REC_OVERLAY_CLEAR;
  pay[1] = 0;
  x9s3PayloadLen = 2;
  s_mapViewThisFrame = false;
}

void st7701s3QueueFill(coord_t x, coord_t y, coord_t w, coord_t h, uint8_t flags, uint8_t level)
{
  if (w <= 0 || h <= 0) {
    return;
  }
  const uint16_t recBytes = (uint16_t)(2 + sizeof(x9s3_fill_t));
  if (x9s3PayloadLen + recBytes > X9S3_MAX_PAYLOAD - X9S3_TAIL_RESERVE) {
    return;
  }
  uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
  dst[0] = X9S3_REC_FILL;
  dst[1] = (uint8_t)sizeof(x9s3_fill_t);
  uint16_t ux = (uint16_t)(int16_t)x;
  uint16_t uy = (uint16_t)(int16_t)y;
  uint16_t uw = (uint16_t)(int16_t)w;
  uint16_t uh = (uint16_t)(int16_t)h;
  dst[2]  = (uint8_t)(ux & 0xFF); dst[3]  = (uint8_t)(ux >> 8);
  dst[4]  = (uint8_t)(uy & 0xFF); dst[5]  = (uint8_t)(uy >> 8);
  dst[6]  = (uint8_t)(uw & 0xFF); dst[7]  = (uint8_t)(uw >> 8);
  dst[8]  = (uint8_t)(uh & 0xFF); dst[9]  = (uint8_t)(uh >> 8);
  dst[10] = flags;
  dst[11] = level & 0x0F;
  x9s3PayloadLen += recBytes;
}

void st7701s3QueueText(coord_t x, coord_t y, const char * utf8, uint8_t utf8Len, uint8_t flags)
{
  if (!utf8 || utf8Len == 0 || x >= LCD_W || y >= LCD_H) {
    return;
  }
  // Reserve 6 bytes for X9S3_REC_THEME + X9S3_REC_BACKLIGHT; cap per-record text at 95 bytes
  while (utf8Len > 0) {
    uint8_t chunk = (utf8Len > 95) ? 95 : utf8Len;
    if (utf8Len > 95) {
      while (chunk > 0 && ((uint8_t)utf8[chunk] & 0xC0) == 0x80) {
        chunk--;
      }
      if (chunk == 0) break;
    }
    uint16_t recBytes = (uint16_t)(2 + sizeof(x9s3_text_t) + chunk);
    if (x9s3PayloadLen + recBytes > X9S3_MAX_PAYLOAD - X9S3_TAIL_RESERVE) {
      break;
    }
    uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
    dst[0] = X9S3_REC_TEXT;
    dst[1] = (uint8_t)(sizeof(x9s3_text_t) + chunk);
    uint16_t ux = (uint16_t)(int16_t)x;
    uint16_t uy = (uint16_t)(int16_t)y;
    dst[2] = (uint8_t)(ux & 0xFF);
    dst[3] = (uint8_t)(ux >> 8);
    dst[4] = (uint8_t)(uy & 0xFF);
    dst[5] = (uint8_t)(uy >> 8);
    dst[6] = flags;
    memcpy(dst + 7, utf8, chunk);
    x9s3PayloadLen += recBytes;
    utf8 += chunk;
    utf8Len -= chunk;
  }
}

void st7701s3QueueIcon(coord_t x, coord_t y, uint8_t iconId, uint8_t flags, uint8_t p1, uint8_t p2, uint8_t p3)
{
  if (iconId == X9S3_ICON_NONE || x >= LCD_W || y >= LCD_H) {
    return;
  }
  const uint16_t recBytes = (uint16_t)(2 + sizeof(x9s3_icon_t));
  if (x9s3PayloadLen + recBytes > X9S3_MAX_PAYLOAD - X9S3_TAIL_RESERVE) {
    return;
  }
  uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
  dst[0] = X9S3_REC_ICON;
  dst[1] = (uint8_t)sizeof(x9s3_icon_t);
  uint16_t ux = (uint16_t)(int16_t)x;
  uint16_t uy = (uint16_t)(int16_t)y;
  dst[2] = (uint8_t)(ux & 0xFF);
  dst[3] = (uint8_t)(ux >> 8);
  dst[4] = (uint8_t)(uy & 0xFF);
  dst[5] = (uint8_t)(uy >> 8);
  dst[6] = iconId;
  dst[7] = flags;
  dst[8] = p1;
  dst[9] = p2;
  dst[10] = p3;
  x9s3PayloadLen += recBytes;
}

void st7701s3QueueHdBegin(uint8_t palId, uint8_t bg)
{
  const uint16_t recBytes = (uint16_t)(2 + sizeof(x9s3_hd_begin_t));
  if (x9s3PayloadLen + recBytes > X9S3_MAX_PAYLOAD - X9S3_TAIL_RESERVE) {
    return;
  }
  uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
  dst[0] = X9S3_REC_HD_BEGIN;
  dst[1] = (uint8_t)sizeof(x9s3_hd_begin_t);
  dst[2] = palId;
  dst[3] = bg & 0x0F;
  x9s3PayloadLen += recBytes;
}

void st7701s3QueuePalette(const uint16_t pal[16])
{
  const uint16_t recBytes = 2 + 32;
  if (!pal || x9s3PayloadLen + recBytes > X9S3_MAX_PAYLOAD - X9S3_TAIL_RESERVE) {
    return;
  }
  uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
  dst[0] = X9S3_REC_PALETTE;
  dst[1] = 32;
  for (int i = 0; i < 16; i++) {
    dst[2 + i * 2]     = (uint8_t)(pal[i] & 0xFF);
    dst[2 + i * 2 + 1] = (uint8_t)(pal[i] >> 8);
  }
  x9s3PayloadLen += recBytes;
}

void st7701s3QueueHdPrim(uint8_t kind, uint8_t color, int16_t x, int16_t y, int16_t w, int16_t h,
                         uint8_t p1, uint8_t p2, uint8_t p3)
{
  const uint16_t recBytes = (uint16_t)(2 + sizeof(x9s3_hd_prim_t));
  if (x9s3PayloadLen + recBytes > X9S3_MAX_PAYLOAD - X9S3_TAIL_RESERVE) {
    return;
  }
  uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
  dst[0] = X9S3_REC_HD_PRIM;
  dst[1] = (uint8_t)sizeof(x9s3_hd_prim_t);
  dst[2] = kind;
  dst[3] = color;
  uint16_t ux = (uint16_t)x, uy = (uint16_t)y, uw = (uint16_t)w, uh = (uint16_t)h;
  dst[4]  = (uint8_t)(ux & 0xFF); dst[5]  = (uint8_t)(ux >> 8);
  dst[6]  = (uint8_t)(uy & 0xFF); dst[7]  = (uint8_t)(uy >> 8);
  dst[8]  = (uint8_t)(uw & 0xFF); dst[9]  = (uint8_t)(uw >> 8);
  dst[10] = (uint8_t)(uh & 0xFF); dst[11] = (uint8_t)(uh >> 8);
  dst[12] = p1;
  dst[13] = p2;
  dst[14] = p3;
  x9s3PayloadLen += recBytes;
}

void st7701s3QueueHdText(int16_t x, int16_t y, const char * utf8, uint8_t utf8Len, uint8_t flags, uint8_t color)
{
  if (!utf8 || utf8Len == 0) {
    return;
  }
  if (utf8Len > 90) {
    utf8Len = 90;
    while (utf8Len > 0 && ((uint8_t)utf8[utf8Len] & 0xC0) == 0x80) {
      utf8Len--;
    }
    if (utf8Len == 0) return;
  }
  const uint16_t recBytes = (uint16_t)(2 + sizeof(x9s3_hd_text_t) + utf8Len);
  if (x9s3PayloadLen + recBytes > X9S3_MAX_PAYLOAD - X9S3_TAIL_RESERVE) {
    return;
  }
  uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
  dst[0] = X9S3_REC_HD_TEXT;
  dst[1] = (uint8_t)(sizeof(x9s3_hd_text_t) + utf8Len);
  uint16_t ux = (uint16_t)x, uy = (uint16_t)y;
  dst[2] = (uint8_t)(ux & 0xFF); dst[3] = (uint8_t)(ux >> 8);
  dst[4] = (uint8_t)(uy & 0xFF); dst[5] = (uint8_t)(uy >> 8);
  dst[6] = flags;
  dst[7] = color & 0x0F;
  memcpy(dst + 8, utf8, utf8Len);
  x9s3PayloadLen += recBytes;
}

void st7701s3QueueHdPolyline(const int16_t * xy, uint8_t count, uint8_t color, uint8_t thick, uint8_t flags)
{
  if (!xy || count < 2) {
    return;
  }
  if (count > X9S3_POLY_MAX_PTS) {
    count = X9S3_POLY_MAX_PTS;
  }
  const uint8_t dataBytes = (uint8_t)(sizeof(x9s3_hd_poly_t) + count * 4);
  const uint16_t recBytes = (uint16_t)(2 + dataBytes);
  if (x9s3PayloadLen + recBytes > X9S3_MAX_PAYLOAD - X9S3_TAIL_RESERVE) {
    return;
  }
  uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
  dst[0] = X9S3_REC_HD_POLY;
  dst[1] = dataBytes;
  dst[2] = color & 0x0F;
  dst[3] = (thick < 1) ? 1 : (thick > 8 ? 8 : thick);
  dst[4] = flags;
  dst[5] = count;
  uint8_t * p = dst + 6;
  for (uint8_t i = 0; i < count; i++) {
    uint16_t ux = (uint16_t)xy[i * 2];
    uint16_t uy = (uint16_t)xy[i * 2 + 1];
    p[0] = (uint8_t)(ux & 0xFF); p[1] = (uint8_t)(ux >> 8);
    p[2] = (uint8_t)(uy & 0xFF); p[3] = (uint8_t)(uy >> 8);
    p += 4;
  }
  x9s3PayloadLen += recBytes;
}

// ============================================================================
// 离线真彩瓦片地图 (.mpack "X9MP" v1) FatFs 二分直读 + 12 槽影子 LRU + 后台分片泵
// ============================================================================
struct __attribute__((packed)) X9MpLayerEntry {
  char     name[12];
  uint8_t  crs;       // 0=WGS84, 1=GCJ02
  uint8_t  z_min;
  uint8_t  z_max;
  uint8_t  reserved;
};

struct __attribute__((packed)) X9MpHeader {
  char           magic[4];       // "X9MP"
  uint16_t       version;        // 1
  uint8_t        layer_count;    // 1..4
  uint8_t        flags;
  uint8_t        z_min;
  uint8_t        z_max;
  uint16_t       reserved0;
  uint32_t       tile_count;
  uint32_t       index_offset;
  uint32_t       data_offset;
  int32_t        center_lat_e7;
  int32_t        center_lon_e7;
  X9MpLayerEntry layers[4];
  uint8_t        pad[32];
};
static_assert(sizeof(X9MpHeader) == 128, "X9MpHeader must be 128 bytes");

struct __attribute__((packed)) X9MpIndexEntry {
  uint64_t key;
  uint32_t offset;
  uint32_t length;
};
static_assert(sizeof(X9MpIndexEntry) == 16, "X9MpIndexEntry must be 16 bytes");

struct X9S3MapSlot {
  bool     valid;
  uint8_t  layer;
  uint8_t  zoom;
  uint32_t tx;
  uint32_t ty;
  uint32_t lastUse;
};

struct X9S3MapReq {
  uint8_t  layer;
  uint8_t  zoom;
  uint32_t tx;
  uint32_t ty;
  uint32_t dist2;
};

static bool         s_mapLoaded = false;
static uint32_t     s_mapLastProbeMs = 0;
static char         s_mapPath[64];
static X9MpHeader   s_mapHdr;
static uint8_t      s_mapEpoch = 1;
static uint32_t     s_mapTick  = 0;
static X9S3MapSlot  s_mapSlots[X9S3_MAP_SLOTS];

// 未命中负缓存（避免飞机飞出 .mpack 范围后每帧重复检索 SD 卡）
#define X9S3_MAP_NEG_MAX 8
static uint64_t     s_mapNegKeys[X9S3_MAP_NEG_MAX];
static uint8_t      s_mapNegPos = 0;

// 本帧待推送可见瓦片队列（按距视口中心从近到远排序）
#define X9S3_MAP_PEND_MAX 10
static X9S3MapReq   s_mapPend[X9S3_MAP_PEND_MAX];
static uint8_t      s_mapPendCount = 0;
static uint8_t      s_mapCurLayer = 0;
static uint8_t      s_mapCurZoom  = 15;
static int32_t      s_mapVisTx0 = 0, s_mapVisTx1 = -1;
static int32_t      s_mapVisTy0 = 0, s_mapVisTy1 = -1;

// 当前正在后台流式推送的单个瓦片状态
static bool         s_mapTxActive  = false;
static uint8_t      s_mapCooldown  = 0;
static uint8_t      s_mapTxSlot    = 0;
static uint8_t      s_mapTxLayer   = 0;
static uint8_t      s_mapTxZoom    = 0;
static uint32_t     s_mapTxX       = 0;
static uint32_t     s_mapTxY       = 0;
static uint32_t     s_mapTxFileOff = 0;
static uint16_t     s_mapTxLen     = 0;
static uint16_t     s_mapTxOffset  = 0;
static uint32_t     s_mapTxCrc     = 0;

static inline uint64_t st7701s3MapKey(uint8_t layer, uint8_t z, uint32_t tx, uint32_t ty)
{
  return ((uint64_t)layer << 56) | ((uint64_t)z << 48) |
         (((uint64_t)tx & 0xFFFFFFULL) << 24) | ((uint64_t)ty & 0xFFFFFFULL);
}

static bool st7701s3MapEndsWithMpack(const char * name)
{
  size_t n = strlen(name);
  if (n < 7) return false;
  const char * ext = name + n - 6;
  static const char kExt[7] = ".mpack";
  for (int i = 0; i < 6; i++) {
    char c = ext[i];
    if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    if (c != kExt[i]) return false;
  }
  return true;
}

static void st7701s3MapClearCache(bool bumpEpoch)
{
  memset(s_mapSlots, 0, sizeof(s_mapSlots));
  memset(s_mapNegKeys, 0, sizeof(s_mapNegKeys));
  s_mapNegPos = 0;
  s_mapTxActive = false;
  s_mapCooldown = 0;
  s_mapPendCount = 0;
  if (bumpEpoch) {
    s_mapEpoch++;
    if (s_mapEpoch == 0) s_mapEpoch = 1;
  }
}

static bool st7701s3MapEnsureLoaded()
{
  if (s_mapLoaded) {
    if (!sdMounted()) {
      s_mapLoaded = false;
      st7701s3MapClearCache(true);
      return false;
    }
    return true;
  }
  if (!sdMounted()) return false;

  uint32_t nowMs = timersGetMsTick();
  if (s_mapLastProbeMs != 0 && (uint32_t)(nowMs - s_mapLastProbeMs) < 2000u) {
    return false;
  }
  s_mapLastProbeMs = nowMs;

  DIR dir;
  if (f_opendir(&dir, "/MAPS") != FR_OK) {
    return false;
  }

  FILINFO fno;
  bool found = false;
  while (f_readdir(&dir, &fno) == FR_OK && fno.fname[0] != '\0') {
    if (fno.fattrib & AM_DIR) continue;
    if (fno.fname[0] == '.') continue;
    if (!st7701s3MapEndsWithMpack(fno.fname)) continue;

    char fullPath[64];
    size_t fnLen = strlen(fno.fname);
    if (6 + fnLen >= sizeof(fullPath)) continue;
    memcpy(fullPath, "/MAPS/", 6);
    memcpy(fullPath + 6, fno.fname, fnLen + 1);

    FIL f;
    if (f_open(&f, fullPath, FA_OPEN_EXISTING | FA_READ) != FR_OK) continue;
    X9MpHeader hdr;
    UINT br = 0;
    bool ok = (f_read(&f, &hdr, sizeof(hdr), &br) == FR_OK && br == sizeof(hdr) &&
               hdr.magic[0] == 'X' && hdr.magic[1] == '9' &&
               hdr.magic[2] == 'M' && hdr.magic[3] == 'P' &&
               hdr.version == 1 && hdr.layer_count >= 1 && hdr.layer_count <= 4 &&
               hdr.tile_count > 0 && hdr.index_offset >= sizeof(hdr));
    f_close(&f);
    if (ok) {
      memcpy(s_mapPath, fullPath, sizeof(s_mapPath));
      s_mapHdr = hdr;
      s_mapLoaded = true;
      st7701s3MapClearCache(true);
      found = true;
      break;
    }
  }
  f_closedir(&dir);
  return found;
}

static void st7701s3Wgs84ToGcj02(double lat, double lon, double & outLat, double & outLon)
{
  if (lon < 72.004 || lon > 137.8347 || lat < 0.8293 || lat > 55.8271) {
    outLat = lat;
    outLon = lon;
    return;
  }
  constexpr double kPi = 3.14159265358979323846;
  constexpr double kA  = 6378245.0;
  constexpr double kEE = 0.00669342162296594323;
  double x = lon - 105.0;
  double y = lat - 35.0;
  double dLat = -100.0 + 2.0 * x + 3.0 * y + 0.2 * y * y + 0.1 * x * y + 0.2 * sqrt(fabs(x));
  dLat += (20.0 * sin(6.0 * x * kPi) + 20.0 * sin(2.0 * x * kPi)) * 2.0 / 3.0;
  dLat += (20.0 * sin(y * kPi) + 40.0 * sin(y / 3.0 * kPi)) * 2.0 / 3.0;
  dLat += (160.0 * sin(y / 12.0 * kPi) + 320.0 * sin(y * kPi / 30.0)) * 2.0 / 3.0;

  double dLon = 300.0 + x + 2.0 * y + 0.1 * x * x + 0.1 * x * y + 0.1 * sqrt(fabs(x));
  dLon += (20.0 * sin(6.0 * x * kPi) + 20.0 * sin(2.0 * x * kPi)) * 2.0 / 3.0;
  dLon += (20.0 * sin(x * kPi) + 40.0 * sin(x / 3.0 * kPi)) * 2.0 / 3.0;
  dLon += (150.0 * sin(x / 12.0 * kPi) + 300.0 * sin(x / 30.0 * kPi)) * 2.0 / 3.0;

  double radLat = lat * (kPi / 180.0);
  double magic = sin(radLat);
  magic = 1.0 - kEE * magic * magic;
  double sqrtMagic = sqrt(magic);
  dLat = (dLat * 180.0) / ((kA * (1.0 - kEE)) / (magic * sqrtMagic) * kPi);
  dLon = (dLon * 180.0) / (kA / sqrtMagic * cos(radLat) * kPi);
  outLat = lat + dLat;
  outLon = lon + dLon;
}

static void st7701s3LatLonToWorldPx(double lat, double lon, uint8_t z, int32_t & wx, int32_t & wy)
{
  constexpr double kPi = 3.14159265358979323846;
  if (lat > 85.05112878) lat = 85.05112878;
  if (lat < -85.05112878) lat = -85.05112878;
  double scale = 256.0 * (double)(1UL << z);
  double fx = (lon + 180.0) / 360.0 * scale;
  double sinLat = sin(lat * (kPi / 180.0));
  double fy = (0.5 - log((1.0 + sinLat) / (1.0 - sinLat)) / (4.0 * kPi)) * scale;
  wx = (int32_t)floor(fx + 0.5);
  wy = (int32_t)floor(fy + 0.5);
}

static int st7701s3MapFindSlot(uint8_t layer, uint8_t z, uint32_t tx, uint32_t ty)
{
  for (int i = 0; i < X9S3_MAP_SLOTS; i++) {
    if (s_mapSlots[i].valid &&
        s_mapSlots[i].layer == layer && s_mapSlots[i].zoom == z &&
        s_mapSlots[i].tx == tx && s_mapSlots[i].ty == ty) {
      return i;
    }
  }
  return -1;
}

static bool st7701s3MapIsNeg(uint64_t key)
{
  for (int i = 0; i < X9S3_MAP_NEG_MAX; i++) {
    if (s_mapNegKeys[i] == key) return true;
  }
  return false;
}

static void st7701s3MapAddNeg(uint64_t key)
{
  s_mapNegKeys[s_mapNegPos] = key;
  s_mapNegPos = (uint8_t)((s_mapNegPos + 1) % X9S3_MAP_NEG_MAX);
}

static bool st7701s3MapLookupTile(FIL & f, uint64_t targetKey, uint32_t & outOff, uint32_t & outLen)
{
  uint32_t lo = 0;
  uint32_t hi = s_mapHdr.tile_count;
  while (lo < hi) {
    uint32_t mid = lo + ((hi - lo) >> 1);
    uint32_t fpos = s_mapHdr.index_offset + mid * (uint32_t)sizeof(X9MpIndexEntry);
    if (f_lseek(&f, fpos) != FR_OK) return false;
    X9MpIndexEntry ent;
    UINT br = 0;
    if (f_read(&f, &ent, sizeof(ent), &br) != FR_OK || br != sizeof(ent)) return false;
    if (ent.key == targetKey) {
      outOff = ent.offset;
      outLen = ent.length;
      return true;
    }
    if (ent.key < targetKey) lo = mid + 1;
    else hi = mid;
  }
  return false;
}

static uint8_t st7701s3MapPickLruSlot()
{
  for (int i = 0; i < X9S3_MAP_SLOTS; i++) {
    if (!s_mapSlots[i].valid) return (uint8_t)i;
  }
  int best = 0;
  uint32_t bestUse = 0xFFFFFFFFu;
  // 优先淘汰非当前视口可见的槽位，避免正在看的瓦片被互相挤掉
  bool foundOffscreen = false;
  for (int i = 0; i < X9S3_MAP_SLOTS; i++) {
    bool vis = (s_mapSlots[i].layer == s_mapCurLayer && s_mapSlots[i].zoom == s_mapCurZoom &&
                (int32_t)s_mapSlots[i].tx >= s_mapVisTx0 && (int32_t)s_mapSlots[i].tx <= s_mapVisTx1 &&
                (int32_t)s_mapSlots[i].ty >= s_mapVisTy0 && (int32_t)s_mapSlots[i].ty <= s_mapVisTy1);
    if (!vis) {
      if (!foundOffscreen || s_mapSlots[i].lastUse < bestUse) {
        foundOffscreen = true;
        bestUse = s_mapSlots[i].lastUse;
        best = i;
      }
    } else if (!foundOffscreen && s_mapSlots[i].lastUse < bestUse) {
      bestUse = s_mapSlots[i].lastUse;
      best = i;
    }
  }
  return (uint8_t)best;
}

void st7701s3QueueMapView(int16_t x, int16_t y, int16_t w, int16_t h,
                          double lat, double lon, uint8_t zoom, uint8_t layer,
                          uint8_t flags, bool forceResync,
                          uint8_t * outZoom, uint8_t * outLayer,
                          uint8_t * outCached, uint8_t * outTotal)
{
  bool loaded = st7701s3MapEnsureLoaded();
  if (forceResync) {
    st7701s3MapClearCache(true);
  }

  uint8_t effLayer = layer;
  uint8_t effZoom  = zoom;
  uint8_t crs = 0;
  if (loaded) {
    if (effLayer >= s_mapHdr.layer_count) effLayer = 0;
    X9MpLayerEntry lm = s_mapHdr.layers[effLayer];
    if (effZoom < lm.z_min) effZoom = lm.z_min;
    if (effZoom > lm.z_max) effZoom = lm.z_max;
    crs = lm.crs;
  } else {
    if (effZoom > 20) effZoom = 20;
  }

  double mLat = lat, mLon = lon;
  if (crs == 1) {
    st7701s3Wgs84ToGcj02(lat, lon, mLat, mLon);
  }

  int32_t cxPx = 0, cyPx = 0;
  st7701s3LatLonToWorldPx(mLat, mLon, effZoom, cxPx, cyPx);

  // 发送 X9S3_REC_MAP_VIEW (22 B)
  const uint16_t recBytes = (uint16_t)(2 + sizeof(x9s3_map_view_t));
  if (x9s3PayloadLen + recBytes <= X9S3_MAX_PAYLOAD - X9S3_TAIL_RESERVE) {
    x9s3_map_view_t mv;
    mv.x        = x;
    mv.y        = y;
    mv.w        = w;
    mv.h        = h;
    mv.cx_px    = cxPx;
    mv.cy_px    = cyPx;
    mv.layer    = effLayer;
    mv.zoom     = effZoom;
    mv.flags    = flags;
    mv.epoch    = s_mapEpoch;
    mv.reserved = 0;
    uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
    dst[0] = X9S3_REC_MAP_VIEW;
    dst[1] = (uint8_t)sizeof(mv);
    memcpy(dst + 2, &mv, sizeof(mv));
    x9s3PayloadLen += recBytes;
  }

  uint8_t cachedVis = 0, totalVis = 0;
  s_mapPendCount = 0;
  s_mapViewThisFrame = loaded;
  s_mapCurLayer = effLayer;
  s_mapCurZoom  = effZoom;

  if (loaded && w > 0 && h > 0) {
    int32_t wx0 = cxPx - (w / 2);
    int32_t wy0 = cyPx - (h / 2);
    int32_t wx1 = wx0 + w - 1;
    int32_t wy1 = wy0 + h - 1;
    int32_t tx0 = (wx0 >= 0) ? (wx0 >> 8) : 0;
    int32_t ty0 = (wy0 >= 0) ? (wy0 >> 8) : 0;
    int32_t tx1 = (wx1 >= 0) ? (wx1 >> 8) : 0;
    int32_t ty1 = (wy1 >= 0) ? (wy1 >> 8) : 0;
    int32_t maxT = (int32_t)((1UL << effZoom) - 1UL);
    if (tx1 > maxT) tx1 = maxT;
    if (ty1 > maxT) ty1 = maxT;

    s_mapVisTx0 = tx0; s_mapVisTx1 = tx1;
    s_mapVisTy0 = ty0; s_mapVisTy1 = ty1;

    // 若用户缩放/切图层/大幅平移使正在传输的旧瓦片不再可见，立即中止以加速新视口首屏
    if (s_mapTxActive &&
        (s_mapTxLayer != effLayer || s_mapTxZoom != effZoom ||
         (int32_t)s_mapTxX < tx0 || (int32_t)s_mapTxX > tx1 ||
         (int32_t)s_mapTxY < ty0 || (int32_t)s_mapTxY > ty1)) {
      s_mapTxActive = false;
    }

    s_mapTick++;
    for (int32_t ty = ty0; ty <= ty1; ty++) {
      for (int32_t tx = tx0; tx <= tx1; tx++) {
        totalVis++;
        int sl = st7701s3MapFindSlot(effLayer, effZoom, (uint32_t)tx, (uint32_t)ty);
        if (sl >= 0) {
          s_mapSlots[sl].lastUse = s_mapTick;
          cachedVis++;
        } else if (s_mapPendCount < X9S3_MAP_PEND_MAX) {
          uint64_t key = st7701s3MapKey(effLayer, effZoom, (uint32_t)tx, (uint32_t)ty);
          if (!st7701s3MapIsNeg(key)) {
            int32_t tcx = tx * 256 + 128 - cxPx;
            int32_t tcy = ty * 256 + 128 - cyPx;
            uint32_t d2 = (uint32_t)(tcx * tcx + tcy * tcy);
            X9S3MapReq req = { effLayer, effZoom, (uint32_t)tx, (uint32_t)ty, d2 };
            // 按距视口中心从近到远插入排序，让飞机脚下的中心瓦片最先弹出
            uint8_t pos = s_mapPendCount++;
            while (pos > 0 && s_mapPend[pos - 1].dist2 > d2) {
              s_mapPend[pos] = s_mapPend[pos - 1];
              pos--;
            }
            s_mapPend[pos] = req;
          }
        }
      }
    }
  }

  if (outZoom)   *outZoom   = effZoom;
  if (outLayer)  *outLayer  = effLayer;
  if (outCached) *outCached = cachedVis;
  if (outTotal)  *outTotal  = totalVis;
}

bool st7701s3GetMapInfo(uint8_t layerIdx, uint8_t * layerCount, uint8_t * zMin, uint8_t * zMax,
                        double * centerLat, double * centerLon,
                        char layerNameOut[13], uint8_t * layerCrs)
{
  bool loaded = st7701s3MapEnsureLoaded();
  if (!loaded) {
    if (layerCount) *layerCount = 0;
    if (zMin) *zMin = 0;
    if (zMax) *zMax = 0;
    if (centerLat) *centerLat = 0.0;
    if (centerLon) *centerLon = 0.0;
    if (layerNameOut) layerNameOut[0] = '\0';
    if (layerCrs) *layerCrs = 0;
    return false;
  }
  uint8_t li = (layerIdx < s_mapHdr.layer_count) ? layerIdx : 0;
  X9MpLayerEntry lm = s_mapHdr.layers[li];
  if (layerCount) *layerCount = s_mapHdr.layer_count;
  if (zMin) *zMin = lm.z_min;
  if (zMax) *zMax = lm.z_max;
  if (centerLat) *centerLat = (double)s_mapHdr.center_lat_e7 * 1e-7;
  if (centerLon) *centerLon = (double)s_mapHdr.center_lon_e7 * 1e-7;
  if (layerNameOut) {
    memcpy(layerNameOut, lm.name, 12);
    layerNameOut[12] = '\0';
  }
  if (layerCrs) *layerCrs = lm.crs;
  return true;
}

// 每帧利用剩余 payload 空间后台推送最多 8 个 240B 瓦片分片 (~1.9 KB/帧)，零阻塞 UI
static void st7701s3PumpMapSync()
{
  if (!s_mapViewThisFrame || !s_mapLoaded || s_imgSyncActive || !sdMounted()) {
    s_mapViewThisFrame = false;
    return;
  }
  s_mapViewThisFrame = false;

  if (s_mapCooldown > 0) {
    s_mapCooldown--;
    return;
  }

  // 预留尾部给 THEME (3B) + BACKLIGHT (3B) + 余量
  const uint16_t kMaxPayload = (uint16_t)(X9S3_MAX_PAYLOAD - 16);
  if (x9s3PayloadLen + 260 > kMaxPayload) return;

  FIL f;
  if (f_open(&f, s_mapPath, FA_OPEN_EXISTING | FA_READ) != FR_OK) {
    s_mapLoaded = false;
    s_mapTxActive = false;
    return;
  }

  // 若当前空闲，从待推送队列取最近的一张未缓存瓦片启动传输
  while (!s_mapTxActive && s_mapPendCount > 0) {
    X9S3MapReq req = s_mapPend[0];
    for (uint8_t i = 1; i < s_mapPendCount; i++) s_mapPend[i - 1] = s_mapPend[i];
    s_mapPendCount--;

    if (st7701s3MapFindSlot(req.layer, req.zoom, req.tx, req.ty) >= 0) continue;

    uint64_t key = st7701s3MapKey(req.layer, req.zoom, req.tx, req.ty);
    uint32_t fOff = 0, fLen = 0;
    if (!st7701s3MapLookupTile(f, key, fOff, fLen) ||
        fLen == 0 || fLen > X9S3_MAP_MAX_JPEG) {
      st7701s3MapAddNeg(key);
      continue;
    }

    // 快速计算该 JPEG 瓦片的 IEEE CRC32（静态 512 B 缓冲节省任务栈，~1 ms）
    if (f_lseek(&f, fOff) != FR_OK) break;
    uint32_t crc = 0;
    uint32_t rem = fLen;
    static uint8_t cbuf[512];
    bool readOk = true;
    while (rem > 0) {
      UINT want = (rem > sizeof(cbuf)) ? (UINT)sizeof(cbuf) : (UINT)rem;
      UINT br = 0;
      if (f_read(&f, cbuf, want, &br) != FR_OK || br != want) {
        readOk = false;
        break;
      }
      crc = st7701s3Crc32Step(crc, cbuf, br);
      rem -= br;
    }
    if (!readOk) break;

    uint8_t slot = st7701s3MapPickLruSlot();
    s_mapSlots[slot].valid = false; // 即将覆盖该槽，先标记失效防止并发命中
    s_mapTxActive  = true;
    s_mapTxSlot    = slot;
    s_mapTxLayer   = req.layer;
    s_mapTxZoom    = req.zoom;
    s_mapTxX       = req.tx;
    s_mapTxY       = req.ty;
    s_mapTxFileOff = fOff;
    s_mapTxLen     = (uint16_t)fLen;
    s_mapTxOffset  = 0;
    s_mapTxCrc     = crc;

    const uint16_t beginRec = (uint16_t)(2 + sizeof(x9s3_map_tile_begin_t));
    if (x9s3PayloadLen + beginRec <= kMaxPayload) {
      x9s3_map_tile_begin_t mb;
      mb.slot       = slot;
      mb.layer      = req.layer;
      mb.zoom       = req.zoom;
      mb.epoch      = s_mapEpoch;
      mb.tx         = req.tx;
      mb.ty         = req.ty;
      mb.jpeg_bytes = (uint16_t)fLen;
      mb.crc32      = crc;
      uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
      dst[0] = X9S3_REC_MAP_TILE_BEGIN;
      dst[1] = (uint8_t)sizeof(mb);
      memcpy(dst + 2, &mb, sizeof(mb));
      x9s3PayloadLen += beginRec;
    }
    break;
  }

  // 每帧推送最多 8 个 240B 分片 (~1.9 KB/帧)，避免拥塞 ESP32 端接收队列
  int chunksSent = 0;
  while (s_mapTxActive && s_mapTxOffset < s_mapTxLen && chunksSent < 8) {
    uint16_t rem = (uint16_t)(s_mapTxLen - s_mapTxOffset);
    uint16_t cLen = (rem > 240u) ? 240u : rem;
    uint16_t recBytes = (uint16_t)(2 + sizeof(x9s3_map_tile_chunk_t) + cLen);
    if (x9s3PayloadLen + recBytes > kMaxPayload) break;

    if (f_lseek(&f, s_mapTxFileOff + (uint32_t)s_mapTxOffset) != FR_OK) {
      s_mapTxActive = false;
      break;
    }
    uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
    UINT br = 0;
    if (f_read(&f, dst + 2 + sizeof(x9s3_map_tile_chunk_t), cLen, &br) != FR_OK || br != cLen) {
      s_mapTxActive = false;
      break;
    }
    x9s3_map_tile_chunk_t mc;
    mc.slot     = s_mapTxSlot;
    mc.reserved = 0;
    mc.offset   = s_mapTxOffset;
    dst[0] = X9S3_REC_MAP_TILE_CHUNK;
    dst[1] = (uint8_t)(sizeof(mc) + cLen);
    memcpy(dst + 2, &mc, sizeof(mc));
    x9s3PayloadLen += recBytes;
    s_mapTxOffset  += cLen;
    chunksSent++;
  }

  // 传完最后一片则发 END 并更新确定性影子 LRU 表，留 1 帧空档给 ESP32 完成 tjpgd 解码
  if (s_mapTxActive && s_mapTxOffset >= s_mapTxLen) {
    const uint16_t endRec = (uint16_t)(2 + sizeof(x9s3_map_tile_end_t));
    if (x9s3PayloadLen + endRec <= kMaxPayload) {
      x9s3_map_tile_end_t me;
      me.slot     = s_mapTxSlot;
      me.reserved = 0;
      me.crc32    = s_mapTxCrc;
      uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
      dst[0] = X9S3_REC_MAP_TILE_END;
      dst[1] = (uint8_t)sizeof(me);
      memcpy(dst + 2, &me, sizeof(me));
      x9s3PayloadLen += endRec;

      X9S3MapSlot & sl = s_mapSlots[s_mapTxSlot];
      sl.valid   = true;
      sl.layer   = s_mapTxLayer;
      sl.zoom    = s_mapTxZoom;
      sl.tx      = s_mapTxX;
      sl.ty      = s_mapTxY;
      sl.lastUse = ++s_mapTick;
      s_mapTxActive = false;
      s_mapCooldown = 1;
    }
  }

  f_close(&f);
}

void st7701s3InvertRect(coord_t x, coord_t y, coord_t w, coord_t h)
{
  if (w <= 0 || h <= 0) {
    return;
  }
  const int16_t x0 = (int16_t)x - 1;
  const int16_t x1 = (int16_t)x + (int16_t)w;
  const int16_t y0 = (int16_t)y - 1;
  const int16_t y1 = (int16_t)y + (int16_t)h;
  uint8_t * pay = x9s3Buf + X9S3_HDR_LEN;
  uint16_t off = 0;
  while (off + 2 <= x9s3PayloadLen) {
    uint8_t rtype = pay[off];
    uint8_t rlen = pay[off + 1];
    if (off + 2 + rlen > x9s3PayloadLen) {
      break;
    }
    if (rtype == X9S3_REC_TEXT && rlen >= sizeof(x9s3_text_t)) {
      int16_t rx = (int16_t)((uint16_t)pay[off + 2] | ((uint16_t)pay[off + 3] << 8));
      int16_t ry = (int16_t)((uint16_t)pay[off + 4] | ((uint16_t)pay[off + 5] << 8));
      if (rx >= x0 && rx < x1 && ry >= y0 && ry < y1) {
        pay[off + 6] ^= X9S3_F_INVERT;
      }
    } else if (rtype == X9S3_REC_ICON && rlen >= sizeof(x9s3_icon_t)) {
      int16_t rx = (int16_t)((uint16_t)pay[off + 2] | ((uint16_t)pay[off + 3] << 8));
      int16_t ry = (int16_t)((uint16_t)pay[off + 4] | ((uint16_t)pay[off + 5] << 8));
      if (rx >= x0 && rx < x1 && ry >= y0 && ry < y1) {
        pay[off + 7] ^= X9S3_F_INVERT;
      }
    }
    off += (uint16_t)(2 + rlen);
  }
}

void st7701s3InvertLine(int8_t line)
{
  if (line < 0 || line >= LCD_LINES) {
    return;
  }
  const int16_t y0 = (int16_t)line * FH;
  const int16_t y1 = y0 + FH;
  uint8_t * pay = x9s3Buf + X9S3_HDR_LEN;
  uint16_t off = 0;
  while (off + 2 <= x9s3PayloadLen) {
    uint8_t rtype = pay[off];
    uint8_t rlen = pay[off + 1];
    if (off + 2 + rlen > x9s3PayloadLen) {
      break;
    }
    if (rtype == X9S3_REC_TEXT && rlen >= sizeof(x9s3_text_t)) {
      int16_t ry = (int16_t)((uint16_t)pay[off + 4] | ((uint16_t)pay[off + 5] << 8));
      if (ry >= y0 && ry < y1) {
        pay[off + 6] ^= X9S3_F_INVERT;
      }
    } else if (rtype == X9S3_REC_ICON && rlen >= sizeof(x9s3_icon_t)) {
      int16_t ry = (int16_t)((uint16_t)pay[off + 4] | ((uint16_t)pay[off + 5] << 8));
      if (ry >= y0 && ry < y1) {
        pay[off + 7] ^= X9S3_F_INVERT;
      }
    }
    off += (uint16_t)(2 + rlen);
  }
}

static int st7701s3ModelTabBit(MenuHandlerFunc f)
{
  if (f == menuModelSelect) return 0;
  if (f == menuModelSetup) return 1;
#if defined(HELI)
  if (f == menuModelHeli) return 2;
#endif
#if defined(FLIGHT_MODES)
  if (f == menuModelFlightModesAll) return 3;
#endif
  if (f == menuModelExposAll) return 4;
  if (f == menuModelMixAll) return 5;
  if (f == menuModelLimits) return 6;
  if (f == menuModelCurvesAll) return 7;
#if defined(GVARS) && defined(FLIGHT_MODES) && (LCD_W >= 212)
  if (f == menuModelGVars) return 8;
#endif
  if (f == menuModelLogicalSwitches) return 9;
  if (f == menuModelSpecialFunctions) return 10;
#if defined(LUA_MODEL_SCRIPTS)
  if (f == menuModelCustomScripts) return 11;
#endif
  if (f == menuModelTelemetry) return 12;
  if (f == menuModelDisplay) return 13;
  return -1;
}

static int st7701s3RadioTabBit(MenuHandlerFunc f)
{
#if defined(RADIO_TOOLS)
  if (f == menuRadioTools) return 0;
#endif
  if (f == menuRadioSdManager) return 1;
  if (f == menuRadioSetup) return 2;
  if (f == menuRadioSpecialFunctions) return 3;
  if (f == menuRadioTrainer) return 4;
  if (f == menuRadioHardware) return 5;
  if (f == menuRadioVersion) return 6;
  return -1;
}

static uint8_t st7701s3ClassifyScreen(uint8_t & tabIndex, uint8_t & tabCount, uint16_t & tabMask)
{
  tabIndex = 0;
  tabCount = 0;
  tabMask  = 0;

#if defined(LUA)
  if (lsScripts != nullptr && scriptInternalData[0].reference == SCRIPT_STANDALONE) {
    return X9S3_SCR_LUA;
  }
  if (menuHandlers[menuLevel] == menuViewTelemetry &&
      TELEMETRY_SCREEN_TYPE(selectedTelemView) == TELEMETRY_SCREEN_TYPE_SCRIPT) {
    return X9S3_SCR_LUA;
  }
#endif

  MenuHandlerFunc h = menuHandlers[menuLevel];
  if (!h) {
    return X9S3_SCR_UNKNOWN;
  }
  if (h == menuMainView) {
    tabIndex = g_model.view;
    tabCount = VIEW_COUNT;
    return X9S3_SCR_MAIN;
  }

  if (h == menuModelCurveOne) {
    return X9S3_SCR_CURVE_EDIT;
  }

  if (h == menuMainViewChannelsMonitor || h == menuChannelsView) {
    return X9S3_SCR_CHANNELS;
  }

  // Graphics-heavy screens stay on the crisp 8bpp color canvas path
  if (h == menuModelExpoOne || h == menuModelMixOne || h == menuModelFailsafe ||
      h == menuViewTelemetry ||
      h == menuRadioCalibration || h == menuFirstCalib ||
      h == menuRadioDiagKeys || h == menuRadioDiagAnalogs ||
      h == menuStatisticsView || h == menuStatisticsDebug || h == menuStatisticsDebug2) {
    return X9S3_SCR_GRAPH_FALLBACK;
  }

  // Check Model menu tab group
  uint8_t enabledCount = 0;
  int foundIdx = -1;
  uint16_t mask = 0;
  for (unsigned i = 0; i < DIM(menuTabModel); i++) {
    if (!menuTabModel[i].isEnabled()) continue;
    int bit = st7701s3ModelTabBit(menuTabModel[i].menuFunc);
    if (bit >= 0) mask |= (uint16_t)(1u << bit);
    if (menuTabModel[i].menuFunc == h) {
      foundIdx = (int)enabledCount;
    }
    enabledCount++;
  }
  if (foundIdx >= 0) {
    tabIndex = (uint8_t)foundIdx;
    tabCount = enabledCount;
    tabMask  = mask;
    if (h == menuModelCurvesAll) return X9S3_SCR_CURVES;
    return (h == menuModelSelect) ? X9S3_SCR_MODEL_SELECT : X9S3_SCR_MODEL_MENU;
  }

  // Check Radio (General) menu tab group
  enabledCount = 0;
  foundIdx = -1;
  mask = 0;
  for (unsigned i = 0; i < DIM(menuTabGeneral); i++) {
    if (!menuTabGeneral[i].isEnabled()) continue;
    int bit = st7701s3RadioTabBit(menuTabGeneral[i].menuFunc);
    if (bit >= 0) mask |= (uint16_t)(1u << bit);
    if (menuTabGeneral[i].menuFunc == h) {
      foundIdx = (int)enabledCount;
    }
    enabledCount++;
  }
  if (foundIdx >= 0) {
    tabIndex = (uint8_t)foundIdx;
    tabCount = enabledCount;
    tabMask  = mask;
    return X9S3_SCR_RADIO_MENU;
  }

  if (h == menuModelSensor) {
    return X9S3_SCR_MODEL_MENU;
  }
  if (h == menuTextView || h == menuAboutView || h == menuMainViewHomeEdit) {
    return X9S3_SCR_RADIO_MENU;
  }

  return X9S3_SCR_GRAPH_FALLBACK;
}

static void st7701s3QueueMainData()
{
  const uint16_t recBytes = (uint16_t)(2 + sizeof(x9s3_ui_main_t));
  if (x9s3PayloadLen + recBytes > X9S3_MAX_PAYLOAD - 6) {
    return;
  }

  x9s3_ui_main_t m;
  memset(&m, 0, sizeof(m));

  size_t mnLen = 0;
  while (mnLen < LEN_MODEL_NAME && mnLen < sizeof(m.model_name) - 1 && g_model.header.name[mnLen] != '\0') {
    mnLen++;
  }
  memcpy(m.model_name, g_model.header.name, mnLen);

  uint8_t fm = mixerCurrentFlightMode;
  m.fm_idx = fm;
#if defined(FLIGHT_MODES)
  size_t fnLen = 0;
  while (fnLen < LEN_FLIGHT_MODE_NAME && fnLen < sizeof(m.fm_name) - 1 && g_model.flightModeData[fm].name[fnLen] != '\0') {
    fnLen++;
  }
  memcpy(m.fm_name, g_model.flightModeData[fm].name, fnLen);
#endif

  m.vbat_100mv = g_vbat100mV;
  m.vbat_bars  = GET_TXBATT_BARS(10);
  m.rssi       = TELEMETRY_RSSI();
  m.rssi_warn  = g_model.rfAlarms.warning;

  uint8_t sf = 0;
  if (TELEMETRY_STREAMING()) sf |= X9S3_MAIN_F_TELEM;
  if (IS_TXBATT_WARNING())   sf |= X9S3_MAIN_F_BATT_WARN;
  if (usbPlugged())          sf |= X9S3_MAIN_F_USB;
  if (isFunctionActive(FUNCTION_LOGS)) sf |= X9S3_MAIN_F_LOGS;
  if (SLAVE_MODE()) {
    if (is_trainer_dsc_connected()) sf |= X9S3_MAIN_F_TRAINEE;
  } else if (isTrainerConnected()) {
    sf |= X9S3_MAIN_F_TRAINER;
  }
  if (UNEXPECTED_SHUTDOWN()) sf |= X9S3_MAIN_F_REBOOT;
  if (rtcIsValid()) {
    sf |= X9S3_MAIN_F_RTC_VALID;
    struct gtm ct;
    gettime(&ct);
    m.rtc_hour = (uint8_t)ct.tm_hour;
    m.rtc_min  = (uint8_t)ct.tm_min;
    m.rtc_sec  = (uint8_t)ct.tm_sec;
  }
  m.status_flags = sf;

#if defined(AUDIO)
  if (requiredSpeakerVolume == 0 || g_eeGeneral.beepMode == e_mode_quiet)
    m.speaker_lvl = 0;
  else if (requiredSpeakerVolume <= 6)
    m.speaker_lvl = 1;
  else if (requiredSpeakerVolume <= 18)
    m.speaker_lvl = 2;
  else
    m.speaker_lvl = 3;
#endif

  for (unsigned i = 0; i < 2; i++) {
    const TimerData & td = g_model.timers[i];
    const TimerState & ts = timersStates[i];
    uint8_t tf = 0;
    int32_t val = ts.val;
    if (td.mode) {
      tf |= X9S3_TMR_F_ENABLED;
      if (ts.state == TMR_RUNNING || ts.state == TMR_NEGATIVE) tf |= X9S3_TMR_F_RUNNING;
      if (ts.val < 0 || ts.state == TMR_NEGATIVE) tf |= X9S3_TMR_F_NEGATIVE;
      if (td.persistent) tf |= X9S3_TMR_F_PERSISTENT;
      if (td.start && td.showElapsed && td.start != ts.val) {
        val = (int32_t)td.start - (int32_t)ts.val;
      }
    }
    m.tmr_val[i]   = val;
    m.tmr_flags[i] = tf;
  }

  int32_t thrRaw = calibratedAnalogs[inputMappingConvertMode(inputMappingGetThrottle())];
  if (g_model.throttleReversed) thrRaw = -thrRaw;
  int32_t thrPct = (thrRaw + RESX) * 100 / (2 * RESX);
  if (thrPct < 0) thrPct = 0;
  else if (thrPct > 100) thrPct = 100;
  m.thr_pct = (uint8_t)thrPct;

  for (unsigned i = 0; i < 4; i++) {
    m.trims[i] = -128;
  }
  for (unsigned i = 0; i < MAX_STICKS && i < 4; i++) {
    unsigned stickIdx = inputMappingConvertMode(i);
    if (stickIdx < 4) {
      trim_t raw = getRawTrimValue(fm, i);
      if (raw.mode != TRIM_MODE_NONE && raw.mode != TRIM_MODE_3POS) {
        int32_t tv = (getTrimValue(fm, i) * 100) / TRIM_MAX;
        if (tv < -100) tv = -100;
        else if (tv > 100) tv = 100;
        m.trims[stickIdx] = (int8_t)tv;
      }
    }
  }

  for (unsigned i = 0; i < 4; i++) {
    int32_t cp = (channelOutputs[i] * 100) / RESX;
    if (cp < -100) cp = -100;
    else if (cp > 100) cp = 100;
    m.ch_pct[i] = (int8_t)cp;
  }

  m.rx_vbat_10mv = -1;
  m.alt_10cm     = (int16_t)-32768;
  if (TELEMETRY_STREAMING()) {
    if (g_model.voltsSource) {
      uint8_t item = g_model.voltsSource - 1;
      if (item < MAX_TELEMETRY_SENSORS && telemetryItems[item].isAvailable()) {
        int32_t div = g_model.telemetrySensors[item].getPrecDivisor();
        if (div <= 0) div = 1;
        int32_t v10 = (telemetryItems[item].value * 100) / div;
        if (v10 < 0) v10 = 0;
        if (v10 > 32767) v10 = 32767;
        m.rx_vbat_10mv = (int16_t)v10;
      }
    }
    if (g_model.altitudeSource && !IS_FAI_ENABLED()) {
      uint8_t item = g_model.altitudeSource - 1;
      if (item < MAX_TELEMETRY_SENSORS && telemetryItems[item].isAvailable()) {
        int32_t div = g_model.telemetrySensors[item].getPrecDivisor();
        if (div <= 0) div = 1;
        int32_t a10 = (telemetryItems[item].value * 10) / div;
        if (a10 < -32767) a10 = -32767;
        if (a10 > 32767) a10 = 32767;
        m.alt_10cm = (int16_t)a10;
      }
    }
  }

  m.sub_view   = g_model.view;
  m.curr_model = g_eeGeneral.currModel;

  uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
  dst[0] = X9S3_REC_UI_MAIN;
  dst[1] = (uint8_t)sizeof(x9s3_ui_main_t);
  memcpy(dst + 2, &m, sizeof(x9s3_ui_main_t));
  x9s3PayloadLen += recBytes;
}

static int8_t st7701s3ClampPct(int32_t v)
{
  if (v < -100) return -100;
  if (v > 100) return 100;
  return (int8_t)v;
}

static void st7701s3QueueMainExtData()
{
  const uint16_t recBytes = (uint16_t)(2 + sizeof(x9s3_ui_main_ext_t));
  if (x9s3PayloadLen + recBytes > X9S3_MAX_PAYLOAD - 6) return;

  x9s3_ui_main_ext_t ext;
  memset(&ext, 0, sizeof(ext));

  int16_t lv = calibratedAnalogs[ADC_MAIN_LV];
  if (g_model.throttleReversed &&
      inputMappingConvertMode(ADC_MAIN_LV) == inputMappingGetThrottle()) {
    lv = -lv;
  }
  int16_t rv = calibratedAnalogs[ADC_MAIN_RV];
  if (g_model.throttleReversed &&
      inputMappingConvertMode(ADC_MAIN_RV) == inputMappingGetThrottle()) {
    rv = -rv;
  }
  ext.sticks[0] = st7701s3ClampPct((int32_t)calibratedAnalogs[ADC_MAIN_LH] * 100 / RESX);
  ext.sticks[1] = st7701s3ClampPct((int32_t)lv * 100 / RESX);
  ext.sticks[2] = st7701s3ClampPct((int32_t)rv * 100 / RESX);
  ext.sticks[3] = st7701s3ClampPct((int32_t)calibratedAnalogs[ADC_MAIN_RH] * 100 / RESX);

  for (unsigned i = 0; i < 4; i++) ext.pots[i] = -128;
  uint8_t maxPots = adcGetMaxInputs(ADC_INPUT_FLEX);
  uint8_t potOff = adcGetInputOffset(ADC_INPUT_FLEX);
  uint8_t slot = 0;
  for (uint8_t i = 0; i < maxPots && slot < 4; i++) {
    if (i == 2 && !IS_SLIDER(i)) continue;
    ext.pots[slot++] = st7701s3ClampPct((int32_t)calibratedAnalogs[potOff + i] * 100 / RESX);
  }

  for (unsigned i = 0; i < 8; i++) ext.switches[i] = -128;
  uint8_t maxSw = switchGetMaxSwitches();
  for (uint8_t i = 0; i < maxSw && i < 8; i++) {
    if (SWITCH_EXISTS(i) && !switchIsFlex(i)) {
      getvalue_t val = getValue(MIXSRC_FIRST_SWITCH + i);
      ext.switches[i] = (val < 0) ? -1 : (val == 0 ? 0 : 1);
    }
  }

  for (int i = 0; i < MAX_LOGICAL_SWITCHES && i < 64; i++) {
    LogicalSwitchData * cs = lswAddress(i);
    if (cs->func != LS_FUNC_NONE) {
      ext.ls_defined[i >> 3] |= (uint8_t)(1u << (i & 7));
      if (getSwitch(SWSRC_FIRST_LOGICAL_SWITCH + i)) {
        ext.ls_active[i >> 3] |= (uint8_t)(1u << (i & 7));
      }
    }
  }

  uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
  dst[0] = X9S3_REC_UI_MAIN_EXT;
  dst[1] = (uint8_t)sizeof(x9s3_ui_main_ext_t);
  memcpy(dst + 2, &ext, sizeof(x9s3_ui_main_ext_t));
  x9s3PayloadLen += recBytes;
}

static void st7701s3QueueCurveData(bool isEdit)
{
  const uint16_t recBytes = (uint16_t)(2 + sizeof(x9s3_ui_curve_t));
  if (x9s3PayloadLen + recBytes > X9S3_MAX_PAYLOAD - 6) return;

  int cidx = isEdit ? (int)s_currIdxSubMenu : ((int)menuVerticalPosition - HEADER_LINE);
  if (cidx < 0) cidx = 0;
  if (cidx >= MAX_CURVES) cidx = MAX_CURVES - 1;

  const CurveHeader & crv = g_model.curves[cidx];
  const int8_t * pts = curveAddress(cidx);
  int npts = 5 + crv.points;
  if (npts < 2) npts = 2;
  if (npts > 17) npts = 17;

  x9s3_ui_curve_t cd;
  memset(&cd, 0, sizeof(cd));
  cd.curve_idx = (uint8_t)cidx;
  cd.type      = crv.type;
  cd.points    = (uint8_t)npts;
  cd.smooth    = crv.smooth ? 1 : 0;
  cd.active_pt = -1;
  cd.edit_axis = 0;

  size_t nl = 0;
  while (nl < sizeof(crv.name) && nl < sizeof(cd.name) - 1 && crv.name[nl] != '\0') {
    cd.name[nl] = crv.name[nl];
    nl++;
  }

  for (int i = 0; i < npts; i++) {
    int8_t x = getCurveX(npts, i);
    if (crv.type == CURVE_TYPE_CUSTOM && i > 0 && i < npts - 1) {
      x = pts[npts + i - 1];
    }
    cd.pt_x[i] = x;
    cd.pt_y[i] = pts[i];

    if (isEdit) {
      uint8_t selMode = 0;
      if (crv.type == CURVE_TYPE_CUSTOM) {
        if (menuVerticalPosition == 4 + 2 * i ||
            (i == npts - 1 && menuVerticalPosition == 4 + npts + npts - 2 - 1)) {
          selMode = 2;
        } else if (i > 0 && menuVerticalPosition == 3 + 2 * i) {
          selMode = 1;
        }
      } else if (menuVerticalPosition == 4 + i) {
        selMode = 2;
      }
      if (selMode > 0) {
        cd.active_pt = (int8_t)i;
        cd.edit_axis = (int8_t)selMode;
      }
    }
  }

  for (int s = 0; s < 33; s++) {
    int xv = -RESX + s * (2 * RESX / 32);
    int yv = applyCustomCurve(xv, (uint8_t)cidx);
    cd.sample_y[s] = st7701s3ClampPct((int32_t)yv * 100 / RESX);
  }

  uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
  dst[0] = X9S3_REC_UI_CURVE;
  dst[1] = (uint8_t)sizeof(x9s3_ui_curve_t);
  memcpy(dst + 2, &cd, sizeof(x9s3_ui_curve_t));
  x9s3PayloadLen += recBytes;
}

extern void st7701s3GetChannelsViewState(bool & secondPage, bool & mixersView);

static void st7701s3QueueChannelsData()
{
  const uint16_t recBytes = (uint16_t)(2 + sizeof(x9s3_ui_channels_t));
  if (x9s3PayloadLen + recBytes > X9S3_MAX_PAYLOAD - 6) return;

  bool secondPage = false;
  bool mixersView = false;
  st7701s3GetChannelsViewState(secondPage, mixersView);

  x9s3_ui_channels_t chd;
  memset(&chd, 0, sizeof(chd));

  uint8_t fl = 0;
  if (mixersView) fl |= X9S3_CH_F_MIXERS;
  if (secondPage) fl |= X9S3_CH_F_SECOND_PG;
  if (g_model.extendedLimits) fl |= X9S3_CH_F_EXT_LIMITS;
  uint8_t u = (g_eeGeneral.ppmunit == PPM_US) ? 2u :
              ((g_eeGeneral.ppmunit == PPM_PERCENT_PREC1) ? 1u : 0u);
  fl |= (uint8_t)((u << X9S3_CH_UNIT_SHIFT) & X9S3_CH_UNIT_MASK);
  chd.flags = fl;
  chd.first_ch = secondPage ? 16 : 0;

  int16_t limits = 512 * 2;
  if (mixersView) limits *= 2;
  else if (g_model.extendedLimits) limits = (int16_t)((int32_t)limits * LIMIT_EXT_PERCENT / 100);
  chd.limits = limits;

  for (uint8_t i = 0; i < 16; i++) {
    uint8_t ch = (uint8_t)(chd.first_ch + i);
    if (ch >= MAX_OUTPUT_CHANNELS) break;
    int32_t val = mixersView ? ex_chans[ch] : channelOutputs[ch];
    if (val > 32767) val = 32767;
    if (val < -32768) val = -32768;
    chd.val[i] = (int16_t)val;

    int32_t dv;
    if (g_eeGeneral.ppmunit == PPM_US) {
      dv = PPM_CH_CENTER(ch) + val / 2;
    } else if (g_eeGeneral.ppmunit == PPM_PERCENT_PREC1) {
      dv = calcRESXto1000(val);
    } else {
      dv = calcRESXto1000(val) / 10;
    }
    if (dv > 32767) dv = 32767;
    if (dv < -32768) dv = -32768;
    chd.disp[i] = (int16_t)dv;

    size_t ncopy = sizeof(g_model.limitData[ch].name);
    if (ncopy > sizeof(chd.names[i])) ncopy = sizeof(chd.names[i]);
    memcpy(chd.names[i], g_model.limitData[ch].name, ncopy);
  }

  uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
  dst[0] = X9S3_REC_UI_CHANNELS;
  dst[1] = (uint8_t)sizeof(x9s3_ui_channels_t);
  memcpy(dst + 2, &chd, sizeof(x9s3_ui_channels_t));
  x9s3PayloadLen += recBytes;
}

static x9s3_home_cfg_t s_homeCfg;
static bool s_homeCfgInit = false;
static bool s_homeCfgLoadedSd = false;

static void st7701s3InitHomeCfgDefault()
{
  memset(&s_homeCfg, 0, sizeof(s_homeCfg));
  s_homeCfg.version    = X9S3_HOME_CFG_VER;
  s_homeCfg.layout     = X9S3_HOME_LAY_1X3;
  s_homeCfg.flags      = X9S3_HOME_F_TRIMS | X9S3_HOME_F_FM | X9S3_HOME_F_TOP_VOLT;
  s_homeCfg.zones[0]   = X9S3_HW_MODEL_BMP;
  s_homeCfg.zones[1]   = X9S3_HW_TIMER1;
  s_homeCfg.zones[2]   = X9S3_HW_OUTPUTS;
  s_homeCfg.zones[3]   = X9S3_HW_TELEM2;
  s_homeCfg.edit_focus = -1;
  s_homeCfgInit = true;
}

static void st7701s3EnsureHomeCfg()
{
  if (!s_homeCfgInit) {
    st7701s3InitHomeCfgDefault();
  }
  if (!s_homeCfgLoadedSd && sdMounted()) {
    s_homeCfgLoadedSd = true;
    FIL f;
    if (f_open(&f, "/RADIO/home_cfg.bin", FA_READ) == FR_OK) {
      x9s3_home_cfg_t tmp;
      UINT br = 0;
      if (f_read(&f, &tmp, sizeof(tmp), &br) == FR_OK && br == sizeof(tmp) &&
          tmp.version == X9S3_HOME_CFG_VER && tmp.layout < X9S3_HOME_LAY_COUNT) {
        for (int i = 0; i < 4; ++i) {
          if (tmp.zones[i] >= X9S3_HW_COUNT) tmp.zones[i] = X9S3_HW_NONE;
        }
        tmp.edit_focus = -1;
        s_homeCfg = tmp;
      }
      f_close(&f);
    }
  }
}

void st7701s3GetHomeCfg(uint8_t & layout, uint8_t & flags, uint8_t zones[4])
{
  st7701s3EnsureHomeCfg();
  layout = s_homeCfg.layout;
  flags  = s_homeCfg.flags;
  memcpy(zones, s_homeCfg.zones, 4);
}

void st7701s3SetHomeCfg(uint8_t layout, uint8_t flags, const uint8_t zones[4], int8_t editFocus, bool saveSd)
{
  st7701s3EnsureHomeCfg();
  s_homeCfg.version    = X9S3_HOME_CFG_VER;
  s_homeCfg.layout     = (layout < X9S3_HOME_LAY_COUNT) ? layout : X9S3_HOME_LAY_1X3;
  s_homeCfg.flags      = flags;
  for (int i = 0; i < 4; ++i) {
    s_homeCfg.zones[i] = (zones[i] < X9S3_HW_COUNT) ? zones[i] : X9S3_HW_NONE;
  }
  s_homeCfg.edit_focus = editFocus;
  if (saveSd && sdMounted()) {
    x9s3_home_cfg_t disk = s_homeCfg;
    disk.edit_focus = -1;
    FIL f;
    if (f_open(&f, "/RADIO/home_cfg.bin", FA_CREATE_ALWAYS | FA_WRITE) == FR_OK) {
      UINT bw = 0;
      f_write(&f, &disk, sizeof(disk), &bw);
      f_close(&f);
    }
  }
}

void st7701s3ResetHomeCfg()
{
  st7701s3InitHomeCfgDefault();
  st7701s3SetHomeCfg(s_homeCfg.layout, s_homeCfg.flags, s_homeCfg.zones, -1, true);
}

static void st7701s3QueueHomeCfg()
{
  st7701s3EnsureHomeCfg();
  const uint16_t recBytes = (uint16_t)(2 + sizeof(x9s3_home_cfg_t));
  if (x9s3PayloadLen + recBytes > X9S3_MAX_PAYLOAD - 6) {
    return;
  }
  uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
  dst[0] = X9S3_REC_HOME_CFG;
  dst[1] = (uint8_t)sizeof(x9s3_home_cfg_t);
  memcpy(dst + 2, &s_homeCfg, sizeof(x9s3_home_cfg_t));
  x9s3PayloadLen += recBytes;
}

void st7701s3EmitUiState(uint8_t popupKind, uint8_t popupSel, uint8_t popupCount,
                         uint8_t popupOffset, uint8_t extraFlags)
{
  const uint16_t recBytes = (uint16_t)(2 + sizeof(x9s3_ui_state_t));
  if (x9s3PayloadLen + recBytes > X9S3_MAX_PAYLOAD - 6) {
    return;
  }

  const bool forcedMainView = (extraFlags & (X9S3_UIF_USB_MSC | X9S3_UIF_ABNORMAL_BOOT)) != 0;
  if (extraFlags & X9S3_UIF_USB_MSC) {
    // 进入 USB SD 卡模式时 SD 已卸载：立即清空地图缓存与探测退避，拔出 USB 后毫秒级重新挂载最新 .mpack
    if (s_mapLoaded || s_mapTxActive) {
      s_mapLoaded = false;
      st7701s3MapClearCache(true);
    }
    s_mapLastProbeMs = 0;
  }

  uint8_t tabIdx = 0, tabCnt = 0;
  uint16_t tabMask = 0;
  uint8_t scrId;
  uint8_t uif = extraFlags;

  if (forcedMainView) {
    // perMain() 在 USB MSC / 异常重启时直接绘制 menuMainView(0) 并绕过 guiMain()；
    // 强制上报 X9S3_SCR_MAIN 并附带完整主界面数据，彻底消除脚本页退回旧画面与模型设置页错乱！
    scrId  = X9S3_SCR_MAIN;
    tabIdx = g_model.view;
    tabCnt = VIEW_COUNT;
  } else {
    scrId = st7701s3ClassifyScreen(tabIdx, tabCnt, tabMask);
    if (isModelMenuDisplayed()) uif |= X9S3_UIF_MODEL_MENU;
    if (isRadioMenuDisplayed()) uif |= X9S3_UIF_RADIO_MENU;
    if (s_copyMode != 0)        uif |= X9S3_UIF_COPY_MODE;
    if (NO_HIGHLIGHT())         uif |= X9S3_UIF_NO_HIGHLIGHT;
#if defined(GVARS)
    if (gvarDisplayTimer > 0)   uif |= X9S3_UIF_GVAR_POPUP;
#endif
  }

  x9s3_ui_state_t st;
  st.screen_id    = scrId;
  st.menu_level   = forcedMainView ? 0 : menuLevel;
  st.tab_index    = tabIdx;
  st.tab_count    = tabCnt;
  st.v_pos        = forcedMainView ? 0 : (uint16_t)menuVerticalPosition;
  st.v_offset     = forcedMainView ? 0 : (uint16_t)menuVerticalOffset;
  st.h_pos        = forcedMainView ? 0 : (int8_t)menuHorizontalPosition;
  st.edit_mode    = forcedMainView ? 0 : s_editMode;
  st.popup_kind   = popupKind;
  st.popup_sel    = popupSel;
  st.popup_count  = popupCount;
  st.popup_offset = popupOffset;
  st.flags        = uif;
  st.tab_mask     = tabMask;
  st.active_fm    = mixerCurrentFlightMode;

  uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
  dst[0] = X9S3_REC_UI_STATE;
  dst[1] = (uint8_t)sizeof(x9s3_ui_state_t);
  memcpy(dst + 2, &st, sizeof(x9s3_ui_state_t));
  x9s3PayloadLen += recBytes;

  if (scrId == X9S3_SCR_MAIN) {
    st7701s3QueueMainData();
    st7701s3QueueModelMeta();
    st7701s3QueueHomeCfg();
    if (g_model.view != VIEW_TIMERS) {
      st7701s3QueueMainExtData();
    }
  } else if (scrId == X9S3_SCR_CURVES || scrId == X9S3_SCR_CURVE_EDIT) {
    st7701s3QueueCurveData(scrId == X9S3_SCR_CURVE_EDIT);
  } else if (scrId == X9S3_SCR_CHANNELS) {
    st7701s3QueueChannelsData();
  }
  if (!(extraFlags & X9S3_UIF_USB_MSC)) {
    st7701s3PumpImgSync();
  }
}

static void st7701s3SendPacket()
{
  st7701s3PumpMapSync();
  if (x9s3PayloadLen + 3 <= X9S3_MAX_PAYLOAD) {
    uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
    dst[0] = X9S3_REC_THEME;
    dst[1] = 1;
    dst[2] = st7701s3GetThemeId();
    x9s3PayloadLen += 3;
  }
  if (x9s3PayloadLen + 3 <= X9S3_MAX_PAYLOAD) {
    uint8_t * dst = x9s3Buf + X9S3_HDR_LEN + x9s3PayloadLen;
    dst[0] = X9S3_REC_BACKLIGHT;
    dst[1] = 1;
    dst[2] = st7701s3GetBacklightPercent();
    x9s3PayloadLen += 3;
  }
  if (x9s3PayloadLen == 0) {
    return;
  }

  uint32_t sum = 0;
  const uint8_t * pay = x9s3Buf + X9S3_HDR_LEN;
  for (uint16_t i = 0; i < x9s3PayloadLen; i++) {
    sum += pay[i];
  }

  x9s3Buf[0] = X9S3_MAGIC0;
  x9s3Buf[1] = X9S3_MAGIC1;
  x9s3Buf[2] = X9S3_MAGIC2;
  x9s3Buf[3] = X9S3_MAGIC3;
  x9s3Buf[4] = (uint8_t)(x9s3PayloadLen & 0xFF);
  x9s3Buf[5] = (uint8_t)(x9s3PayloadLen >> 8);
  x9s3Buf[6] = (uint8_t)(sum & 0xFF);
  x9s3Buf[7] = (uint8_t)((sum >> 8) & 0xFF);

  LCD_A0_HIGH();
  LCD_NCS_LOW();
  const uint16_t total = (uint16_t)(X9S3_HDR_LEN + x9s3PayloadLen);
  for (uint16_t i = 0; i < total; i++) {
    st7701s3SpiSendByte(x9s3Buf[i]);
  }
  while (LCD_SPI->SR & SPI_SR_BSY) {
  }
  (void)LCD_SPI->DR;
  (void)LCD_SPI->SR;
  LCD_NCS_HIGH();

  x9s3PayloadLen = 0;
}
#endif // ST7701_S3_LCD && !BOOT

void lcdRefreshWait()
{
  WAIT_FOR_DMA_END();
}

void lcdRefresh(bool wait)
{
  if (!lcdInitFinished) {
    lcdInitFinish();
  }

#if LCD_W == 128
  uint8_t * p = displayBuf;
#if defined(LCD_W_OFFSET)
  lcdWriteCommand(LCD_W_OFFSET);
#endif
  for (uint8_t y=0; y < 8; y++, p+=LCD_W) {
#if defined(SSD1309_LCD)
    lcdPageSet(y);
    lcdColumnSet(0);
#else
    lcdWriteCommand(0x10); // Column addr 0
    lcdWriteCommand(0xB0 | y); // Page addr y
#if !defined(LCD_VERTICAL_INVERT)
    lcdWriteCommand(0x04);
#endif
#endif

    LCD_NCS_LOW();
    LCD_A0_HIGH();

    lcd_busy = true;
    LCD_DMA_Stream->CR &= ~DMA_SxCR_EN; // Disable DMA
    LCD_DMA->HIFCR = LCD_DMA_FLAGS; // Write ones to clear bits
    LCD_DMA_Stream->M0AR = (uint32_t)p;
    LCD_DMA_Stream->CR |= DMA_SxCR_EN | DMA_SxCR_TCIE; // Enable DMA & TC interrupts
    LCD_SPI->CR2 |= SPI_CR2_TXDMAEN;

    WAIT_FOR_DMA_END();

    LCD_NCS_HIGH();
    LCD_A0_HIGH();
  }
#else
  // Wait if previous DMA transfer still active
  WAIT_FOR_DMA_END();
#if defined(ST7701_S3_LCD) && !defined(BOOT)
  st7701s3SendPacket();
#endif
  lcd_busy = true;

  lcdWriteAddress(0, 0);

  LCD_NCS_LOW();
  LCD_A0_HIGH();

  LCD_DMA_Stream->CR &= ~DMA_SxCR_EN; // Disable DMA
  LCD_DMA->HIFCR = LCD_DMA_FLAGS; // Write ones to clear bits

  LCD_DMA_Stream->CR |= DMA_SxCR_EN | DMA_SxCR_TCIE; // Enable DMA & TC interrupts
  LCD_SPI->CR2 |= SPI_CR2_TXDMAEN;
#endif
}

extern "C" void LCD_DMA_Stream_IRQHandler()
{
  DEBUG_INTERRUPT(INT_LCD);

  LCD_DMA_Stream->CR &= ~DMA_SxCR_TCIE; // Stop interrupt
  LCD_DMA->HIFCR |= LCD_DMA_FLAG_INT; // Clear interrupt flag
  LCD_SPI->CR2 &= ~SPI_CR2_TXDMAEN;
  LCD_DMA_Stream->CR &= ~DMA_SxCR_EN; // Disable DMA

  while (LCD_SPI->SR & SPI_SR_BSY) {
    /* Wait for SPI to finish sending data
    The DMA TX End interrupt comes two bytes before the end of SPI transmission,
    therefore we have to wait here.
    */
  }
  LCD_NCS_HIGH();
  lcd_busy = false;
}

/*
  Proper method for turning of LCD module. It must be used,
  otherwise we might damage LCD crystals in the long run!
*/
void lcdOff()
{
  WAIT_FOR_DMA_END();

  /*
  LCD Sleep mode is also good for draining capacitors and enables us
  to re-init LCD without any delay
  */
  lcdWriteCommand(0xAE); // LCD sleep
#if defined(OLED_VCC_CS)
  gpio_clear(OLED_VCC_CS);
  delay_ms(100);
#else
  delay_ms(3); // Wait for caps to drain
#endif
}

void lcdReset()
{
  LCD_NCS_HIGH();
  LCD_RST_LOW();
#if LCD_W == 128
  delay_ms(150);
#else
  delay_ms(1); // Only 3 us needed according to data-sheet, we use 1 ms
#endif
  LCD_RST_HIGH();
}

/*
  Starts LCD initialization routine. It should be called as
  soon as possible after the reset because LCD takes a lot of
  time to properly power-on.

  Make sure that delay_ms() is functional before calling this function!
*/
void lcdInit()
{
  lcdHardwareInit();

  if (IS_LCD_RESET_NEEDED()) {
    lcdReset();
  }
}

/*
  Finishes LCD initialization. It is called auto-magically when first LCD command is
  issued by the other parts of the code.
*/

#if defined(RADIO_X9DP2019) || defined(RADIO_X7ACCESS)
  #define LCD_DELAY_NEEDED() true
#else
  #define LCD_DELAY_NEEDED() (!WAS_RESET_BY_WATCHDOG_OR_SOFTWARE())
#endif

void lcdInitFinish()
{
  lcdInitFinished = true;

  /*
    LCD needs longer time to initialize in low temperatures. The data-sheet
    mentions a time of at least 150 ms. The delay of 1300 ms was obtained
    experimentally. It was tested down to -10 deg Celsius.

    The longer initialization time seems to only be needed for regular Taranis,
    the Taranis Plus (9XE) has been tested to work without any problems at -18 deg Celsius.
    Therefore the delay for T+ is lower.

    If radio is reset by watchdog or boot-loader the wait is skipped, but the LCD
    is initialized in any case.

    This initialization is needed in case the user moved power switch to OFF and
    then immediately to ON position, because lcdOff() was called. In any case the LCD
    initialization (without reset) is also recommended by the data sheet.
  */

  if (LCD_DELAY_NEEDED()) {
    uint32_t end = timersGetMsTick() + RESET_WAIT_DELAY_MS;
    while (timersGetMsTick() < end);
  }

  lcdStart();
#if defined(SSD1309_LCD)
  lcdClearRam();
#endif
  lcdWriteCommand(0xAF); // dc2=1, IC into exit SLEEP MODE, dc3=1 gray=ON, dc4=1 Green Enhanc mode disabled
  delay_ms(20); // needed for internal DC-DC converter startup
}

void lcdSetRefVolt(uint8_t val)
{
  if (!lcdInitFinished) {
    lcdInitFinish();
  }

#if defined(ST7701_S3_LCD) && !defined(BOOT)
  // 4.58" 桥接模式已随帧通过 X9S3_REC_THEME 同步主题，不再在帧尾追加裸 0x81 命令干扰 SPI burst 帧边界
  (void)val;
  return;
#endif

#if LCD_W != 128
  WAIT_FOR_DMA_END();
#endif

#if defined(RADIO_V14LCD)
  lcdWriteCommand(0x81);                      // Set Vop
  lcdWriteCommand(val+LCD_CONTRAST_OFFSET+20);// 0-255
#else
  lcdWriteCommand(0x81); // Set Vop
  lcdWriteCommand(val+LCD_CONTRAST_OFFSET); // 0-255
#endif
}

#if LCD_W == 128
void lcdSetInvert(bool invert)
{
   lcdWriteCommand(invert ? 0xA7 : 0xA6);
}
#endif
