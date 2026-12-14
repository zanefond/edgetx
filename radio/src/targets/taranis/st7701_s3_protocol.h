// protocol.h — X9D+ (STM32 EdgeTX) -> ESP32-S3 display bridge wire protocol
// 本文件可原样拷贝到 EdgeTX 主机侧驱动使用（纯 C，无依赖）。
//
// ============================================================================
// 1) 兼容模式（零修改原版 EdgeTX X9D+ 单色屏固件即可点亮）
// ----------------------------------------------------------------------------
//  原版 lcd_driver_spi.cpp（SPI3 mode 3）每次刷新发送：
//      A0=0: 0x00 0x10 0x60 0x70            (lcdWriteAddress(0,0), 每字节一次 CS)
//      A0=1: displayBuf[6784]               (一次 CS + DMA)
//  displayBuf 布局：byte[(y/2)*212 + x]，偶数行 y 在低 4 位，奇数行在高 4 位，
//  灰度 0 = 背景，15 = 全黑（前景）。
//  其他命令：0x81 v（对比度 v = 160 + contrast），0xAE 关显示，0xAF 开显示。
//
//  桥接板以“总线静默 ≥ CONFIG_BRIDGE_QUIET_MS”切分 burst：
//      burst 最后 6784 字节 = 一帧；之前的字节 = 前导区（命令 / 扩展包）。
//
// 2) 扩展模式（修改后的 EdgeTX 主机驱动 -DST7701_S3_LCD=ON 使用）
// ----------------------------------------------------------------------------
//  在同一次刷新 burst 中、lcdWriteAddress 之前，以 A0=1 发送 1 个或多个扩展包：
//
//      +------+------+------+------+---------+---------+------------------+
//      | 'X'  | '9'  | 'S'  | '3'  | len(LE) | sum(LE) | payload[len]     |
//      +------+------+------+------+---------+---------+------------------+
//        u8     u8     u8     u8      u16       u16
//      sum = 16 位累加和（payload 所有字节相加，取低 16 位）
//
//  payload = 连续的记录 record：[u8 type][u8 rlen][rlen 字节数据]
//  注意：扩展包与帧之间的空隙必须 < 1 ms（同一 burst）；扩展包总长 ≤ X9S3_MAX_PAYLOAD。
// ============================================================================
#pragma once
#include <stdint.h>

#define X9_LCD_W              212
#define X9_LCD_H              64
#define X9_FRAME_BYTES        (X9_LCD_W * X9_LCD_H / 2)   // 6784

#define X9S3_MAGIC0           'X'
#define X9S3_MAGIC1           '9'
#define X9S3_MAGIC2           'S'
#define X9S3_MAGIC3           '3'
#define X9S3_HDR_LEN          8
#define X9S3_MAX_PAYLOAD      4096

enum x9s3_rec_type {
    X9S3_REC_THEME         = 0x01, // u8 theme_id (0..X9S3_THEME_COUNT-1)
    X9S3_REC_BACKLIGHT     = 0x02, // u8 percent (0..100), 0 = off
    X9S3_REC_OVERLAY_CLEAR = 0x03, // (no data) 清除所有叠加层
    X9S3_REC_TEXT          = 0x04, // x9s3_text_t + UTF-8 文本（不含 \0）
    X9S3_REC_FILL          = 0x05, // x9s3_fill_t ：以灰度填充矩形（用于擦除主机低清汉字区域）
    X9S3_REC_ORIGIN        = 0x06, // i16 x, i16 y ：修改 4x 放大图在 960x320 中的位置
    X9S3_REC_PING          = 0x07, // (no data) 仅用于主机探测，桥接板串口打印
};

#define X9S3_THEME_COUNT      7

// 文本/填充坐标：flags 含 X9S3_F_SRC_COORDS 时为 212x64 源坐标（自动 ×4 + origin），
// 否则为 960x320 横屏逻辑坐标。
#define X9S3_F_INVERT         0x01  // 反色（深色块上画浅色字）
#define X9S3_F_SRC_COORDS     0x02
#define X9S3_F_HALF           0x04  // 兼容旧版：等同于 X9S3_SIZE_SML

// 扩展字号编码（bits 2..4）：与旧版 bit2=X9S3_F_HALF 完全兼容
#define X9S3_F_SIZE_MASK      0x1C
#define X9S3_F_SIZE_SHIFT     2
#define X9S3_SIZE_STD         0     // 标准 28px（对应英文 5x7 ×4 = 28px）
#define X9S3_SIZE_SML         1     // 小号 24px（对应英文 4x6 ×4 = 24px，flags bit2=1 兼容旧 HALF）
#define X9S3_SIZE_TINY        2     // 极小 20px（对应英文 3x5 ×4 = 20px）
#define X9S3_SIZE_MID         3     // 中号 40px（对应英文 8x10 ×4 = 40px）
#define X9S3_SIZE_DBL         4     // 大号 56px（对应英文 10x14 ×4 = 56px）
#define X9S3_MAKE_SIZE(sz)    (((uint8_t)(sz) << X9S3_F_SIZE_SHIFT) & X9S3_F_SIZE_MASK)
#define X9S3_GET_SIZE(fl)     (((fl) & X9S3_F_SIZE_MASK) >> X9S3_F_SIZE_SHIFT)

typedef struct __attribute__((packed)) {
    int16_t x;
    int16_t y;
    uint8_t flags;
    // uint8_t utf8[rlen - 5];
} x9s3_text_t;

typedef struct __attribute__((packed)) {
    int16_t x;
    int16_t y;
    int16_t w;
    int16_t h;
    uint8_t flags;   // X9S3_F_SRC_COORDS
    uint8_t level;   // 灰度 0..15
} x9s3_fill_t;

// X9FT (STHeiti Medium 28px) ASCII 0x20..0x7E 物理像素步进表（与 ESP32-S3 font.bin 严格一致）
static inline uint8_t x9s3AsciiAdv28(uint8_t c)
{
    static const uint8_t adv[95] = {
        /* 0x20..0x2F */  7,  8,  9, 20, 16, 22, 21,  6, 10, 10, 12, 17,  8,  9,  8, 12,
        /* 0x30..0x3F */ 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,  8,  8, 17, 17, 17, 14,
        /* 0x40..0x4F */ 24, 21, 16, 23, 21, 15, 14, 24, 19,  6, 14, 17, 13, 26, 21, 24,
        /* 0x50..0x5F */ 17, 24, 17, 14, 12, 18, 20, 27, 17, 17, 13, 10, 17, 10, 19, 14,
        /* 0x60..0x6F */ 11, 19, 19, 18, 19, 18,  9, 19, 17,  6,  6, 14,  6, 26, 17, 18,
        /* 0x70..0x7E */ 19, 19,  8, 11,  9, 17, 16, 23, 13, 15, 12, 10, 19, 10, 17
    };
    return (c >= 0x20 && c <= 0x7E) ? adv[c - 0x20] : 16;
}
