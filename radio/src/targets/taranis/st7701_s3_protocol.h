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
    X9S3_REC_OVERLAY_CLEAR = 0x03, // (no data) 清除所有叠加层（同时退出本帧 HD 全彩模式）
    X9S3_REC_TEXT          = 0x04, // x9s3_text_t + UTF-8 文本（不含 \0）
    X9S3_REC_FILL          = 0x05, // x9s3_fill_t ：以灰度填充矩形（用于擦除主机低清汉字区域）
    X9S3_REC_ORIGIN        = 0x06, // i16 x, i16 y ：修改 4x 放大图在 960x320 中的位置
    X9S3_REC_PING          = 0x07, // (no data) 仅用于主机探测，桥接板串口打印
    X9S3_REC_ICON          = 0x08, // x9s3_icon_t ：高清抗锯齿图标与矢量控件
    X9S3_REC_HD_BEGIN      = 0x09, // x9s3_hd_begin_t ：开启本帧 904x276 16色全彩 HD 模式
    X9S3_REC_PALETTE       = 0x0A, // uint16_t rgb565[16] (32B) ：本帧自定义 16 色 RGB565 调色板
    X9S3_REC_HD_PRIM       = 0x0B, // x9s3_hd_prim_t ：904x276 高清彩色矢量图元
    X9S3_REC_HD_TEXT       = 0x0C, // x9s3_hd_text_t + UTF-8 ：904x276 高清彩色文字（支持对齐）
    X9S3_REC_UI_STATE      = 0x0D, // x9s3_ui_state_t ：当前界面语义状态（页面/层级/标签/焦点/编辑/弹窗）
    X9S3_REC_UI_MAIN       = 0x0E, // x9s3_ui_main_t  ：主界面结构化遥测/计时/微调/通道数据
    X9S3_REC_MODEL_META    = 0x0F, // x9s3_model_meta_t：模型完整 UTF-8 中文名 + 图片名 + 文件 CRC32
    X9S3_REC_IMG_BEGIN     = 0x10, // x9s3_img_begin_t ：开始同步一张新的模型彩图（仅首次/修改时发一次）
    X9S3_REC_IMG_CHUNK     = 0x11, // x9s3_img_chunk_t + 数据片（每片 ≤240 B）
    X9S3_REC_IMG_END       = 0x12, // x9s3_img_end_t   ：彩图传输结束并校验写入 ESP32 片内 Flash
    X9S3_REC_UI_CURVE      = 0x13, // x9s3_ui_curve_t  ：曲线页/曲线编辑页实时曲线采样与控制点
    X9S3_REC_UI_MAIN_EXT   = 0x14, // x9s3_ui_main_ext_t：主界面子视图（摇杆/开关/旋钮/逻辑开关）
    X9S3_REC_UI_CHANNELS   = 0x15, // x9s3_ui_channels_t：通道查看 / 混控查看 16 通道实时数据
    X9S3_REC_HD_POLY       = 0x16, // x9s3_hd_poly_t + int16_t xy[count*2]：904x276 高清硬件折线图元
    X9S3_REC_MAP_VIEW      = 0x17, // x9s3_map_view_t (22 B)：904x276 视口离线真彩瓦片底图合成（正北朝上）
    X9S3_REC_MAP_TILE_BEGIN= 0x18, // x9s3_map_tile_begin_t (18 B)：开始流式推送 256x256 Baseline JPEG 瓦片至 PSRAM 槽
    X9S3_REC_MAP_TILE_CHUNK= 0x19, // x9s3_map_tile_chunk_t (4 B) + uint8_t data[<=240]
    X9S3_REC_MAP_TILE_END  = 0x1A, // x9s3_map_tile_end_t (6 B)：CRC32 校验并触发 ESP32 ROM tjpgd 解码落槽
    X9S3_REC_HOME_CFG      = 0x1B, // x9s3_home_cfg_t (10 B)：首页自定义布局与组件配置（ColorLCD 风格）
};

enum x9s3_home_layout {
    X9S3_HOME_LAY_1X3 = 0, // 三栏并列 (左/中/右 3 格)
    X9S3_HOME_LAY_1P2 = 1, // 左大右双 (1 大 + 2 扁, ColorLCD 1+2)
    X9S3_HOME_LAY_2P1 = 2, // 左双右大 (2 扁 + 1 大, ColorLCD 2+1)
    X9S3_HOME_LAY_2X2 = 3, // 四格均分 (2x2 4 格)
    X9S3_HOME_LAY_COUNT
};

enum x9s3_home_widget {
    X9S3_HW_NONE      = 0,  // 空
    X9S3_HW_MODEL_BMP = 1,  // 模型图
    X9S3_HW_TIMER1    = 2,  // 计时器 1
    X9S3_HW_TIMER2    = 3,  // 计时器 2
    X9S3_HW_TIMERS    = 4,  // 双计时器 (T1+T2)
    X9S3_HW_OUTPUTS   = 5,  // 通道输出 (CH1-4)
    X9S3_HW_THROTTLE  = 6,  // 油门监控
    X9S3_HW_RXBT      = 7,  // 接收电压 (RxBt)
    X9S3_HW_RSSI      = 8,  // 信号强度 (RSSI)
    X9S3_HW_ALT       = 9,  // 高度计 (Alt)
    X9S3_HW_TXBAT     = 10, // 遥控电压 (TxBat)
    X9S3_HW_TELEM2    = 11, // 遥测双显 (RxBt+Alt)
    X9S3_HW_COUNT
};

#define X9S3_HOME_CFG_VER      1
#define X9S3_HOME_F_TRIMS      0x01 // 显示四路微调滑块
#define X9S3_HOME_F_FM         0x02 // 底部居中显示当前飞行模式
#define X9S3_HOME_F_TOP_VOLT   0x04 // 顶栏显示电池电压数值

typedef struct __attribute__((packed)) {
    uint8_t version;       // X9S3_HOME_CFG_VER
    uint8_t layout;        // enum x9s3_home_layout (0..3)
    uint8_t flags;         // X9S3_HOME_F_*
    uint8_t zones[4];      // enum x9s3_home_widget (0..11) for Zone 1..4
    int8_t  edit_focus;    // -1=正常显示; 0..3=编辑预览高亮区域
    uint8_t reserved[2];
} x9s3_home_cfg_t;         // 10 bytes

#define X9S3_MAP_SLOTS         12
#define X9S3_MAP_TILE_SIZE     256
#define X9S3_MAP_MAX_JPEG      (32 * 1024)

#define X9S3_MAP_F_DARK_GRID   0x01  // 缺失瓦片区采用深色底+网格（DarkBlue/Dark），否则浅色底（Default）
#define X9S3_MAP_F_DIM_BG      0x02  // 预留：轻微压暗底图
#define X9S3_MAP_F_BORDER      0x04  // 在地图视口四周绘 1px 主题边框

#define X9S3_IMG_W             120
#define X9S3_IMG_H             72
#define X9S3_IMG_FMT_RGB565    1
#define X9S3_IMG_PIX_BYTES     (X9S3_IMG_W * X9S3_IMG_H * 2)  // 17280 B

enum x9s3_screen_id {
    X9S3_SCR_UNKNOWN        = 0,
    X9S3_SCR_MAIN           = 1,
    X9S3_SCR_MODEL_SELECT   = 2,
    X9S3_SCR_MODEL_MENU     = 3,
    X9S3_SCR_RADIO_MENU     = 4,
    X9S3_SCR_GRAPH_FALLBACK = 5,
    X9S3_SCR_LUA            = 6,
    X9S3_SCR_CURVES         = 7,
    X9S3_SCR_CURVE_EDIT     = 8,
    X9S3_SCR_CHANNELS       = 9,
};

enum x9s3_popup_kind {
    X9S3_POPUP_NONE         = 0,
    X9S3_POPUP_MENU         = 1,
    X9S3_POPUP_CONFIRM      = 2,
    X9S3_POPUP_INFO         = 3,
    X9S3_POPUP_WAIT         = 4,
    X9S3_POPUP_ASTERISK     = 5,
    X9S3_POPUP_INPUT        = 6,
};

#define X9S3_UIF_MODEL_MENU    0x01
#define X9S3_UIF_RADIO_MENU    0x02
#define X9S3_UIF_COPY_MODE     0x04
#define X9S3_UIF_NO_HIGHLIGHT  0x08
#define X9S3_UIF_GVAR_POPUP    0x10
#define X9S3_UIF_USB_MSC       0x20
#define X9S3_UIF_ABNORMAL_BOOT 0x40

#define X9S3_MAIN_F_TELEM      0x01
#define X9S3_MAIN_F_BATT_WARN  0x02
#define X9S3_MAIN_F_USB        0x04
#define X9S3_MAIN_F_LOGS       0x08
#define X9S3_MAIN_F_TRAINEE    0x10
#define X9S3_MAIN_F_TRAINER    0x20
#define X9S3_MAIN_F_REBOOT     0x40
#define X9S3_MAIN_F_RTC_VALID  0x80

#define X9S3_TMR_F_ENABLED     0x01
#define X9S3_TMR_F_RUNNING     0x02
#define X9S3_TMR_F_NEGATIVE    0x04
#define X9S3_TMR_F_PERSISTENT  0x08

#define X9S3_CH_F_MIXERS       0x01
#define X9S3_CH_F_SECOND_PG    0x02
#define X9S3_CH_F_EXT_LIMITS   0x04
#define X9S3_CH_UNIT_SHIFT     3
#define X9S3_CH_UNIT_MASK      0x18 // 0=%, 1=%.1, 2=us

#define X9S3_HD_OX            28
#define X9S3_HD_OY            22
#define X9S3_HD_W             904
#define X9S3_HD_H             276
#define X9S3_HD_PAL_COUNT     4

enum x9s3_hd_prim_kind {
    X9S3_PRIM_FILL_RECT   = 1,
    X9S3_PRIM_RECT        = 2,
    X9S3_PRIM_ROUND_RECT  = 3,
    X9S3_PRIM_LINE        = 4,
    X9S3_PRIM_CIRCLE      = 5,
    X9S3_PRIM_ARC         = 6,
    X9S3_PRIM_BAR         = 7,
    X9S3_PRIM_TRI         = 8,
    X9S3_PRIM_HORIZON     = 9,
};

enum x9s3_icon_id {
    X9S3_ICON_NONE         = 0,

    // 顶部状态栏图标（原生 4× 高清抗锯齿位图）
    X9S3_ICON_SPEAKER0     = 1,   // 静音 (32x32, 8x8 src)
    X9S3_ICON_SPEAKER1     = 2,   // 低音量 1波 (32x32)
    X9S3_ICON_SPEAKER2     = 3,   // 中音量 2波 (32x32)
    X9S3_ICON_SPEAKER3     = 4,   // 高音量 3波 (32x32)
    X9S3_ICON_RSSI         = 5,   // 射频天线 (36x32, 9x8 src)
    X9S3_ICON_ALTITUDE     = 6,   // 高度山峰 (36x32, 9x8 src)
    X9S3_ICON_SD           = 7,   // SD卡徽章 (44x36, 11x9 src)
    X9S3_ICON_LOGS         = 8,   // 日志记录徽章 (44x36)
    X9S3_ICON_TRAINER      = 9,   // 教练主机徽章 (44x36)
    X9S3_ICON_TRAINEE      = 10,  // 学员从机徽章 (44x36)
    X9S3_ICON_USB          = 11,  // USB连接徽章 (44x36)
    X9S3_ICON_REBOOT       = 12,  // 异常重启警告徽章 (44x36)

    // 参数化高清矢量控件（由 ESP32-S3 直接按参数抗锯齿渲染）
    X9S3_ICON_CHECKBOX     = 16,  // p1: checked(0/1), flags: INVERT=focused (28x28)
    X9S3_ICON_SLIDER       = 17,  // p1: width_src, p2: value, p3: max, flags: INVERT=focused
    X9S3_ICON_BATTERY      = 18,  // p1: bars(0..10), p2: blink_hide(0/1) (56x28)
    X9S3_ICON_RSSI_BARS    = 19,  // p1: bars(0..10), p2: blink_hide(0/1) (52x28)
    X9S3_ICON_SCROLLBAR    = 20,  // p1: h_src, p2: thumb_ofs_px, p3: thumb_h_px

    // 行内高清符号图标（24x28 基准，随 X9S3_GET_SIZE(flags) 等比抗锯齿缩放）
    X9S3_ICON_CHECKMARK    = 32,  // 勾选 ✓（复用供 checkbox 内部绘制）
    X9S3_ICON_DEGREE       = 33,  // ° (CHAR_BW_DEGREE '@')
    X9S3_ICON_GE           = 34,  // ≥ (CHAR_BW_GREATEREQUAL '}')
    X9S3_ICON_INVERT_TILDE = 35,  // ~ 反相符号 ('{')
    X9S3_ICON_ARROW_R      = 36,  // → (CHAR_RIGHT 0x80 / '~' 0x7E)
    X9S3_ICON_ARROW_L      = 37,  // ← (CHAR_LEFT  0x81 / 0x7F)
    X9S3_ICON_ARROW_U      = 38,  // ↑ (CHAR_UP    0x82)
    X9S3_ICON_ARROW_D      = 39,  // ↓ (CHAR_DOWN  0x83)
    X9S3_ICON_INLINE_SPK   = 40,  // 行内喇叭 (0x84)
    X9S3_ICON_INLINE_WAVE  = 41,  // 行内声波 (0x85)
    X9S3_ICON_DELTA        = 42,  // Δ (CHAR_DELTA 0x88)
    X9S3_ICON_STICK        = 43,  // 摇杆 (CHAR_STICK 0x89)
    X9S3_ICON_POT          = 44,  // 旋钮 (CHAR_POT 0x8A)
    X9S3_ICON_SLIDER_SYM   = 45,  // 侧滑杆 (CHAR_SLIDER 0x8B)
    X9S3_ICON_SWITCH       = 46,  // 拨动开关 (CHAR_SWITCH 0x8C)
    X9S3_ICON_TRIM         = 47,  // 微调 (CHAR_TRIM 0x8D)
    X9S3_ICON_INPUT        = 48,  // 输入源 (CHAR_INPUT 0x8E)
    X9S3_ICON_FUNCTION     = 49,  // 特殊功能 (CHAR_FUNCTION 0x8F)
    X9S3_ICON_CYC          = 50,  // 直机混控 CYC (CHAR_CYC 0x90)
    X9S3_ICON_TRAINER_SYM  = 51,  // 教练源 (CHAR_TRAINER 0x91)
    X9S3_ICON_CHANNEL      = 52,  // 通道源 (CHAR_CHANNEL 0x92)
    X9S3_ICON_TELEMETRY    = 53,  // 回传遥测 (CHAR_TELEMETRY 0x93)
    X9S3_ICON_LUA          = 54,  // Lua 脚本 (CHAR_LUA 0x94)
};

#define X9S3_THEME_COUNT      3

// 文本/填充坐标：flags 含 X9S3_F_SRC_COORDS 时为 212x64 源坐标（自动 ×4 + origin），
// 否则为 960x320 横屏逻辑坐标。
#define X9S3_F_INVERT         0x01  // 反色（深色块上画浅色字）
#define X9S3_F_SRC_COORDS     0x02
#define X9S3_F_HALF           0x04  // 兼容旧版：等同于 X9S3_SIZE_SML
#define X9S3_F_ERASE_BLIT     0x80  // X9S3_REC_FILL 专用：从主机帧重绘该矩形（擦除下层叠层，保留弹窗边框/高亮）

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

#define X9S3_F_ALIGN_MASK     0x60
#define X9S3_F_ALIGN_SHIFT    5
#define X9S3_ALIGN_LEFT       0
#define X9S3_ALIGN_CENTER     1
#define X9S3_ALIGN_RIGHT      2
#define X9S3_MAKE_ALIGN(al)   (((uint8_t)(al) << X9S3_F_ALIGN_SHIFT) & X9S3_F_ALIGN_MASK)
#define X9S3_GET_ALIGN(fl)    (((fl) & X9S3_F_ALIGN_MASK) >> X9S3_F_ALIGN_SHIFT)

#define X9S3_BAR_VERTICAL     0x80
#define X9S3_BAR_BIPOLAR      0x40
#define X9S3_BAR_RADIUS_MASK  0x0F

#define X9S3_POLY_MAX_PTS     60
#define X9S3_POLY_CLOSED      0x01
#define X9S3_POLY_DOTS        0x02
#define X9S3_POLY_DOT_LAST    0x04
#define X9S3_POLY_DASHED      0x08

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

typedef struct __attribute__((packed)) {
    int16_t x;
    int16_t y;
    uint8_t icon_id; // enum x9s3_icon_id
    uint8_t flags;   // X9S3_F_INVERT | X9S3_F_SRC_COORDS | X9S3_MAKE_SIZE(sz)
    uint8_t p1;      // 控件参数 1
    uint8_t p2;      // 控件参数 2
    uint8_t p3;      // 控件参数 3
} x9s3_icon_t;

typedef struct __attribute__((packed)) {
    uint8_t pal_id;  // 0..X9S3_HD_PAL_COUNT-1
    uint8_t bg;      // 0..15
} x9s3_hd_begin_t;

typedef struct __attribute__((packed)) {
    uint8_t kind;    // enum x9s3_hd_prim_kind
    uint8_t color;   // 0..15 (HORIZON: lo4=sky, hi4=gnd)
    int16_t x;
    int16_t y;
    int16_t w;
    int16_t h;
    uint8_t p1;
    uint8_t p2;
    uint8_t p3;
} x9s3_hd_prim_t;

typedef struct __attribute__((packed)) {
    int16_t x;
    int16_t y;
    uint8_t flags;   // X9S3_MAKE_SIZE(sz) | X9S3_MAKE_ALIGN(al)
    uint8_t color;   // 0..15
    // uint8_t utf8[rlen - 6];
} x9s3_hd_text_t;

typedef struct __attribute__((packed)) {
    uint8_t color;   // 0..15
    uint8_t thick;   // 1..8
    uint8_t flags;   // X9S3_POLY_*
    uint8_t count;   // 2..X9S3_POLY_MAX_PTS
    // int16_t xy[count * 2]; // little-endian x0,y0,x1,y1,...
} x9s3_hd_poly_t;

typedef struct __attribute__((packed)) {
    uint8_t  screen_id;
    uint8_t  menu_level;
    uint8_t  tab_index;
    uint8_t  tab_count;
    uint16_t v_pos;
    uint16_t v_offset;
    int8_t   h_pos;
    int8_t   edit_mode;
    uint8_t  popup_kind;
    uint8_t  popup_sel;
    uint8_t  popup_count;
    uint8_t  popup_offset;
    uint8_t  flags;
    uint16_t tab_mask;      // bit k = 1 表示官方第 k 个菜单图标已启用（精准 1:1 映射）
    uint8_t  active_fm;     // 当前生效飞行模式 (0..8)
} x9s3_ui_state_t;          // 18 bytes

typedef struct __attribute__((packed)) {
    uint8_t  curve_idx;     // 0-based (CV1 = 0)
    uint8_t  type;          // 0=Standard, 1=Custom
    uint8_t  points;        // 实际点数 (2..17)
    uint8_t  smooth;        // 0 or 1
    int8_t   active_pt;     // -1=列表页; 0..points-1=编辑页当前高亮控制点
    int8_t   edit_axis;     // 0=无, 1=编辑X, 2=编辑Y
    char     name[6];       // 曲线名称 (NUL 结尾)
    int8_t   pt_x[17];      // 控制点 X (-100..+100)
    int8_t   pt_y[17];      // 控制点 Y (-100..+100)
    int8_t   sample_y[33];  // x=-100..+100 等距 33 点采样输出 (-100..+100)
} x9s3_ui_curve_t;          // 79 bytes

typedef struct __attribute__((packed)) {
    int8_t   sticks[4];     // [LH, LV, RV, RH] (-100..+100)
    int8_t   pots[4];       // [S1, S2, LS, RS] (-100..+100; -128=无)
    int8_t   switches[8];   // [SA..SH]: -1=UP, 0=MID, +1=DOWN, -128=无
    uint8_t  ls_defined[8]; // L01..L64 已定义位图
    uint8_t  ls_active[8];  // L01..L64 当前激活位图
} x9s3_ui_main_ext_t;       // 32 bytes

typedef struct __attribute__((packed)) {
    uint8_t  flags;         // X9S3_CH_F_*
    uint8_t  first_ch;      // 0 (CH1..16) 或 16 (CH17..32)
    int16_t  limits;        // 满量程基准 (1024 / 1536 / 2048)
    int16_t  val[16];       // 原始通道/混控值 (-2048..+2048)
    int16_t  disp[16];      // 精确显示数值 (us / 0.1% / %)
    char     names[16][6];  // 通道名（最多 6 字节，不保证 NUL 结尾）
} x9s3_ui_channels_t;       // 164 bytes

typedef struct __attribute__((packed)) {
    char     model_name[16];
    uint8_t  fm_idx;
    char     fm_name[12];
    uint8_t  vbat_100mv;
    uint8_t  vbat_bars;
    uint8_t  rssi;
    uint8_t  rssi_warn;
    uint8_t  status_flags;
    uint8_t  speaker_lvl;
    uint8_t  rtc_hour;
    uint8_t  rtc_min;
    uint8_t  rtc_sec;
    int32_t  tmr_val[2];
    uint8_t  tmr_flags[2];
    uint8_t  thr_pct;
    int8_t   trims[4];
    int8_t   ch_pct[4];
    int16_t  rx_vbat_10mv;
    int16_t  alt_10cm;
    uint8_t  sub_view;
    uint8_t  curr_model;
} x9s3_ui_main_t;

typedef struct __attribute__((packed)) {
    char     bitmap_name[12]; // 模型图片文件名（不含 .bmp 后缀，NUL 结尾）
    uint32_t bitmap_crc32;    // SD 卡图片文件 CRC32（0 表示无自定义图，仅按名匹配内置图）
    char     model_utf8[24];  // 完整 UTF-8 中文/英文模型名（最多 8 个汉字，NUL 结尾）
} x9s3_model_meta_t;

typedef struct __attribute__((packed)) {
    char     name[12];        // 图片文件名（不含扩展名，小写，NUL 结尾）
    uint32_t crc32;           // SD 卡原文件 CRC32（用于去重与缓存命中）
    uint16_t width;           // 像素宽（X9S3_IMG_W = 120）
    uint16_t height;          // 像素高（X9S3_IMG_H = 72）
    uint8_t  fmt;             // X9S3_IMG_FMT_RGB565 = 1
    uint8_t  reserved;
    uint32_t data_bytes;      // 总像素字节数（17280）
} x9s3_img_begin_t;

typedef struct __attribute__((packed)) {
    uint32_t offset;          // 字节偏移
    // uint8_t data[rlen - 4];
} x9s3_img_chunk_t;

typedef struct __attribute__((packed)) {
    uint32_t crc32;           // 像素载荷 IEEE CRC32
    uint32_t data_bytes;      // 总像素字节数
} x9s3_img_end_t;

typedef struct __attribute__((packed)) {
    int16_t  x;               // 视口左上角 X（904x276 HD 坐标系）
    int16_t  y;               // 视口左上角 Y
    int16_t  w;               // 视口宽
    int16_t  h;               // 视口高
    int32_t  cx_px;           // 地图中心 Web Mercator 世界像素 X (zoom 级别, 256px/tile)
    int32_t  cy_px;           // 地图中心 Web Mercator 世界像素 Y
    uint8_t  layer;           // 图层索引 (0..3)
    uint8_t  zoom;            // 缩放级别 (0..20)
    uint8_t  flags;           // X9S3_MAP_F_*
    uint8_t  epoch;           // 重同步代次（递增时清空 ESP32 端旧槽）
    uint16_t reserved;        // 预留填 0
} x9s3_map_view_t;            // 22 bytes

typedef struct __attribute__((packed)) {
    uint8_t  slot;            // 目标 PSRAM 缓存槽 (0..X9S3_MAP_SLOTS-1)
    uint8_t  layer;           // 图层索引 (0..3)
    uint8_t  zoom;            // 缩放级别
    uint8_t  epoch;           // 与 MAP_VIEW 一致的代次
    uint32_t tx;              // 瓦片 X 编号
    uint32_t ty;              // 瓦片 Y 编号
    uint16_t jpeg_bytes;      // Baseline JPEG 总字节数 (1..32768)
    uint32_t crc32;           // JPEG 载荷 IEEE CRC32
} x9s3_map_tile_begin_t;      // 18 bytes

typedef struct __attribute__((packed)) {
    uint8_t  slot;            // 目标槽 (0..11)
    uint8_t  reserved;
    uint16_t offset;          // 字节偏移
    // uint8_t data[rlen - 4];
} x9s3_map_tile_chunk_t;      // 4 bytes header

typedef struct __attribute__((packed)) {
    uint8_t  slot;            // 目标槽 (0..11)
    uint8_t  reserved;
    uint32_t crc32;           // JPEG 载荷 IEEE CRC32
} x9s3_map_tile_end_t;        // 6 bytes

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

static inline uint8_t x9s3CharToIcon(uint8_t c)
{
    switch (c) {
    case '@':  return X9S3_ICON_DEGREE;
    case '{':  return X9S3_ICON_INVERT_TILDE;
    case '}':  return X9S3_ICON_GE;
    case '~':  return X9S3_ICON_ARROW_R;
    case 0x7F: return X9S3_ICON_ARROW_L;
    case 0x80: return X9S3_ICON_ARROW_R;
    case 0x81: return X9S3_ICON_ARROW_L;
    case 0x82: return X9S3_ICON_ARROW_U;
    case 0x83: return X9S3_ICON_ARROW_D;
    case 0x84: return X9S3_ICON_INLINE_SPK;
    case 0x85: return X9S3_ICON_INLINE_WAVE;
    case 0x88: return X9S3_ICON_DELTA;
    case 0x89: return X9S3_ICON_STICK;
    case 0x8A: return X9S3_ICON_POT;
    case 0x8B: return X9S3_ICON_SLIDER_SYM;
    case 0x8C: return X9S3_ICON_SWITCH;
    case 0x8D: return X9S3_ICON_TRIM;
    case 0x8E: return X9S3_ICON_INPUT;
    case 0x8F: return X9S3_ICON_FUNCTION;
    case 0x90: return X9S3_ICON_CYC;
    case 0x91: return X9S3_ICON_TRAINER_SYM;
    case 0x92: return X9S3_ICON_CHANNEL;
    case 0x93: return X9S3_ICON_TELEMETRY;
    case 0x94: return X9S3_ICON_LUA;
    default:   return X9S3_ICON_NONE;
    }
}

static inline uint8_t x9s3IconBaseW28(uint8_t iconId)
{
    switch (iconId) {
    case X9S3_ICON_DEGREE:      return 18;
    case X9S3_ICON_ARROW_U:
    case X9S3_ICON_ARROW_D:
    case X9S3_ICON_INLINE_SPK:
    case X9S3_ICON_INLINE_WAVE: return 20;
    default:                    return 24;
    }
}

static inline int x9s3IsPlainHdAscii(uint8_t c)
{
    return (c >= 0x20 && c <= 0x7E) && (x9s3CharToIcon(c) == X9S3_ICON_NONE);
}
