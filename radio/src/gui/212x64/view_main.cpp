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

#include "edgetx.h"
#include "hal/trainer_driver.h"
#include "hal/adc_driver.h"
#include "hal/switch_driver.h"
#include "hal/usb_driver.h"

#include "switches.h"
#include "input_mapping.h"
#if defined(ST7701_S3_LCD) && !defined(BOOT)
  #include "st7701_s3_protocol.h"
#endif

#define BIGSIZE       MIDSIZE
#define LBOX_CENTERX  (BOX_WIDTH/2 + 16)
#define RBOX_CENTERX  (LCD_W-LBOX_CENTERX-1)
#define MODELNAME_X   (15)
#define MODELNAME_Y   (11)
#define VBATT_X       (MODELNAME_X+26)
#define VBATT_Y       (FH+3)
#define VBATTUNIT_Y   VBATT_Y
#define BITMAP_X      ((LCD_W-64)/2)
#define BITMAP_Y      (LCD_H/2)
#define PHASE_X       BITMAP_X
#define PHASE_Y       (3*FH)
#define TIMERS_X      145
#define TIMERS_Y      20
#define TIMERS_H      25
#define TIMERS_R      193
#define REBOOT_X      (LCD_W-FW)
#define VSWITCH_X(i)  (((i>=MAX_LOGICAL_SWITCHES*3/4) ? BITMAP_X+28 : ((i>=MAX_LOGICAL_SWITCHES/2) ? BITMAP_X+25 : ((i>=MAX_LOGICAL_SWITCHES/4) ? 21 : 18))) + 3*i)
#define VSWITCH_Y     (LCD_H-9)
#define TRIM_LH_X     (32+9)
#define TRIM_LV_X     10
#define TRIM_RV_X     (LCD_W-11)
#define TRIM_RH_X     (LCD_W-32-9)

#define TRIM_LEN 27

const unsigned char logo_taranis[]  = {
#include "logo.lbm"
};

const unsigned char icons[]  = {
#include "icons.lbm"
};

#define ICON_RSSI     0, 9
#define ICON_SPEAKER0 9, 8
#define ICON_SPEAKER1 17, 8
#define ICON_SPEAKER2 25, 8
#define ICON_SPEAKER3 33, 8
#define ICON_SD       41, 11
#define ICON_LOGS     51, 11
#define ICON_TRAINER  61, 11
#define ICON_TRAINEE  71, 11
#define ICON_USB      81, 11
#define ICON_REBOOT   91, 11
#define ICON_ALTITUDE 102, 9

#if defined(ASTERISK) || (!defined(USE_WATCHDOG) && !defined(SIMU)) || defined(LOG_TELEMETRY) || \
    defined(LOG_BLUETOOTH) || defined(DEBUG_LATENCY)

static bool isAsteriskDisplayed() {
  return true;
}

#else

#include "hal/abnormal_reboot.h"

static bool isAsteriskDisplayed() {  
  return UNEXPECTED_SHUTDOWN();
}
#endif

void doMainScreenGraphics()
{
  int16_t calibStickVert = calibratedAnalogs[ADC_MAIN_LV];
  if (g_model.throttleReversed &&
      inputMappingConvertMode(ADC_MAIN_LV) == inputMappingGetThrottle()) {
    calibStickVert = -calibStickVert;
  }
  drawStick(LBOX_CENTERX, calibratedAnalogs[ADC_MAIN_LH], calibStickVert);

  calibStickVert = calibratedAnalogs[ADC_MAIN_RV];
  if (g_model.throttleReversed &&
      inputMappingConvertMode(ADC_MAIN_RV) == inputMappingGetThrottle()) {
    calibStickVert = -calibStickVert;
  }
  drawStick(RBOX_CENTERX, calibratedAnalogs[ADC_MAIN_RH], calibStickVert);
}

void displayTrims(uint8_t phase)
{
  static uint8_t x[] = { TRIM_LH_X, TRIM_LV_X, TRIM_RV_X, TRIM_RH_X };
  static uint8_t vert[] = { 0, 1, 1, 0 };

  for (unsigned int i = 0; i < MAX_STICKS; i++) {
    if(getRawTrimValue(phase, i).mode == TRIM_MODE_NONE || getRawTrimValue(phase, i).mode == TRIM_MODE_3POS)
      continue;

    coord_t ym;
    unsigned int stickIndex = inputMappingConvertMode(i);
    coord_t xm = x[stickIndex];

    uint32_t att = ROUND;
    int32_t trim = getTrimValue(phase, i);
    int32_t val = trim;
    bool exttrim = false;

    if (val < TRIM_MIN || val > TRIM_MAX) {
      exttrim = true;
    }
    val = (val * TRIM_LEN) / TRIM_MAX;
    if (val < -TRIM_LEN) {
      val = -TRIM_LEN;
    }
    else if (val > TRIM_LEN) {
      val = TRIM_LEN;
    }

    if (vert[i]) {
      ym = 31;
      lcdDrawSolidVerticalLine(xm, ym-TRIM_LEN, TRIM_LEN*2);
      if (i!=2 || !g_model.thrTrim) {
        lcdDrawSolidVerticalLine(xm-1, ym-1,  3);
        lcdDrawSolidVerticalLine(xm+1, ym-1,  3);
      }
      ym -= val;
      lcdDrawFilledRect(xm-3, ym-3, 7, 7, SOLID, att|ERASE);
      if (trim >= 0) {
        lcdDrawSolidHorizontalLine(xm-1, ym-1,  3);
      }
      if (trim <= 0) {
        lcdDrawSolidHorizontalLine(xm-1, ym+1,  3);
      }
      if (exttrim) {
        lcdDrawSolidHorizontalLine(xm-1, ym,  3);
      }
      if (g_model.displayTrims != DISPLAY_TRIMS_NEVER && trim != 0) {
        if (g_model.displayTrims == DISPLAY_TRIMS_ALWAYS || (trimsDisplayTimer > 0 && (trimsDisplayMask & (1<<i)))) {
          lcdDrawNumber(trim>0 ? 22 : 54, xm-2, -abs(trim), RIGHT|TINSIZE|VERTICAL);
        }
      }
    }
    else {
      ym = 60;
      lcdDrawSolidHorizontalLine(xm-TRIM_LEN, ym, TRIM_LEN*2);
      lcdDrawSolidHorizontalLine(xm-1, ym-1,  3);
      lcdDrawSolidHorizontalLine(xm-1, ym+1,  3);
      xm += val;
      lcdDrawFilledRect(xm-3, ym-3, 7, 7, SOLID, att|ERASE);
      if (trim >= 0) {
        lcdDrawSolidVerticalLine(xm+1, ym-1,  3);
      }
      if (trim <= 0) {
        lcdDrawSolidVerticalLine(xm-1, ym-1,  3);
      }
      if (exttrim) {
        lcdDrawSolidVerticalLine(xm, ym-1,  3);
      }
      if (g_model.displayTrims != DISPLAY_TRIMS_NEVER && trim != 0) {
        if (g_model.displayTrims == DISPLAY_TRIMS_ALWAYS || (trimsDisplayTimer > 0 && (trimsDisplayMask & (1<<i)))) {
          lcdDrawNumber((stickIndex==0 ? TRIM_LH_X : TRIM_RH_X)+(trim>0 ? -11 : 20), ym-2, -abs(trim), RIGHT|TINSIZE);
        }
      }
    }
    lcdDrawSquare(xm-3, ym-3, 7, att);
  }
}

// Pots & sliders
// X9E: only sliders (1 to 4)
// Other: POT1, POT2, SLIDERS1 and SLIDER2
//
static const coord_t _pot_slots[] = {
  3, LCD_H / 2 + 1,         // SLIDER1 (x,y)
  LCD_W - 5, LCD_H / 2 + 1, // SLIDER2 (x,y)
  3, 1,                     // SLIDER3 (x,y)
  LCD_W - 5, 1,             // SLIDER4 (x,y)
};

void drawSliders()
{
  uint8_t slot_idx = 0;
  uint8_t max_pots = adcGetMaxInputs(ADC_INPUT_FLEX);
  uint8_t offset = adcGetInputOffset(ADC_INPUT_FLEX);

  for (uint8_t i = 0; i < max_pots; i++) {

    // TODO: move this into board implementation
#if defined(PCBX9E)
    // Only sliders
    if (!IS_SLIDER(i)) continue;
#else
    // Skip POT3
    if (i == 2 && !IS_SLIDER(i)) continue;
#endif
    
    coord_t x = _pot_slots[slot_idx++];
    coord_t y = _pot_slots[slot_idx++];

    lcdDrawSolidVerticalLine(x, y, LCD_H / 2 - 2);
    lcdDrawSolidVerticalLine(x + 1, y, LCD_H / 2 - 2);

    // calculate once per loop
    y += LCD_H / 2 - 4;
    y -= ((calibratedAnalogs[offset + i] + RESX) * (LCD_H / 2 - 4) / (RESX * 2));
    lcdDrawSolidVerticalLine(x - 1, y, 2);
    lcdDrawSolidVerticalLine(x + 2, y, 2);
  }
}

#define BAR_X        14
#define BAR_Y        1
#define BAR_W        184
#define BAR_H        9
#define BAR_NOTIFS_X BAR_X+133
#define BAR_VOLUME_X BAR_X+147
#define BAR_TIME_X   BAR_X+159

void displayTopBarGauge(coord_t x, int count, bool blinking=false)
{
  if (!blinking || BLINK_ON_PHASE)
    lcdDrawFilledRect(x+1, BAR_Y+2, 11, 5, SOLID, ERASE);
  for (int i=0; i<count; i+=2)
    lcdDrawSolidVerticalLine(x+2+i, BAR_Y+3, 3);
}

#define LCD_NOTIF_ICON(x, icon) \
 lcdDrawRleBitmap(x, BAR_Y, icons, icon); \
 lcdDrawSolidHorizontalLine(x, BAR_Y+8, 11)

void displayTopBar()
{
  uint8_t batt_icon_x;
  uint8_t altitude_icon_x;

  /* Tx voltage */
  putsVBat(BAR_X+2, BAR_Y+1, LEFT);
  batt_icon_x = lcdLastRightPos;
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
  st7701s3QueueIcon(batt_icon_x+FW, BAR_Y+1, X9S3_ICON_BATTERY, X9S3_F_SRC_COORDS,
                    (uint8_t)GET_TXBATT_BARS(10),
                    (IS_TXBATT_WARNING() && !BLINK_ON_PHASE) ? 1 : 0, 0);
#else
  lcdDrawRect(batt_icon_x+FW, BAR_Y+1, 13, 7);
  lcdDrawSolidVerticalLine(batt_icon_x+FW+13, BAR_Y+2, 5);
#endif

  if (TELEMETRY_STREAMING()) {
    /* RSSI */
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
    st7701s3QueueIcon(batt_icon_x+3*FW+3, BAR_Y, X9S3_ICON_RSSI, X9S3_F_SRC_COORDS);
    st7701s3QueueIcon(batt_icon_x+5*FW, BAR_Y+1, X9S3_ICON_RSSI_BARS, X9S3_F_SRC_COORDS,
                      (uint8_t)(TELEMETRY_RSSI() / 10),
                      (TELEMETRY_RSSI() > 0 && TELEMETRY_RSSI() < g_model.rfAlarms.warning && !BLINK_ON_PHASE) ? 1 : 0, 0);
#else
    LCD_ICON(batt_icon_x+3*FW+3, BAR_Y, ICON_RSSI);
    lcdDrawRect(batt_icon_x+5*FW, BAR_Y+1, 13, 7);
#endif

    /* Rx voltage */
    altitude_icon_x = batt_icon_x+7*FW+3;
    if (g_model.voltsSource) {
      uint8_t item = g_model.voltsSource-1;
      if (item < MAX_TELEMETRY_SENSORS) {
        TelemetryItem & voltsItem = telemetryItems[item];
        if (voltsItem.isAvailable()) {
          drawSensorCustomValue(batt_icon_x+7*FW+2, BAR_Y+1, item, voltsItem.value, LEFT);
          altitude_icon_x = lcdLastRightPos+1;
        }
      }
    }

    /* Altitude */
    if (g_model.altitudeSource && !IS_FAI_ENABLED()) {
      uint8_t item = g_model.altitudeSource - 1;
      if (item < MAX_TELEMETRY_SENSORS) {
        TelemetryItem & altitudeItem = telemetryItems[item];
        if (altitudeItem.isAvailable()) {
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
          st7701s3QueueIcon(altitude_icon_x, BAR_Y, X9S3_ICON_ALTITUDE, X9S3_F_SRC_COORDS);
#else
          LCD_ICON(altitude_icon_x, BAR_Y, ICON_ALTITUDE);
#endif
          int32_t value = altitudeItem.value / g_model.telemetrySensors[item].getPrecDivisor();
          drawValueWithUnit(altitude_icon_x+2*FW-1, BAR_Y+1, value, g_model.telemetrySensors[item].unit, LEFT);
        }
      }
    }
  }

  /* Notifs icons */
  coord_t x = BAR_NOTIFS_X;
  if (isAsteriskDisplayed()) {
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
    st7701s3QueueIcon(x, BAR_Y, X9S3_ICON_REBOOT, X9S3_F_SRC_COORDS);
#else
    LCD_NOTIF_ICON(x, ICON_REBOOT);
#endif
    x -= 12;
  }

  if (usbPlugged()) {
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
    st7701s3QueueIcon(x, BAR_Y, X9S3_ICON_USB, X9S3_F_SRC_COORDS);
#else
    LCD_NOTIF_ICON(x, ICON_USB);
#endif
    x -= 12;
  }

  if (SLAVE_MODE()) {
    if (is_trainer_dsc_connected()) {
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
      st7701s3QueueIcon(x, BAR_Y, X9S3_ICON_TRAINEE, X9S3_F_SRC_COORDS);
#else
      LCD_NOTIF_ICON(x, ICON_TRAINEE);
#endif
      x -= 12;
    }
  }
  else if (isTrainerConnected()) {
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
    st7701s3QueueIcon(x, BAR_Y, X9S3_ICON_TRAINER, X9S3_F_SRC_COORDS);
#else
    LCD_NOTIF_ICON(x, ICON_TRAINER);
#endif
    x -= 12;
  }

  if (isFunctionActive(FUNCTION_LOGS)) {
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
    st7701s3QueueIcon(x, BAR_Y, X9S3_ICON_LOGS, X9S3_F_SRC_COORDS);
#else
    LCD_NOTIF_ICON(x, ICON_LOGS);
#endif
    x -= 12;
  }

  /* Audio volume */
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
  uint8_t spkIcon;
  if (requiredSpeakerVolume == 0 || g_eeGeneral.beepMode == e_mode_quiet)
    spkIcon = X9S3_ICON_SPEAKER0;
  else if (requiredSpeakerVolume <= 6)
    spkIcon = X9S3_ICON_SPEAKER1;
  else if (requiredSpeakerVolume <= 18)
    spkIcon = X9S3_ICON_SPEAKER2;
  else
    spkIcon = X9S3_ICON_SPEAKER3;
  st7701s3QueueIcon(BAR_VOLUME_X, BAR_Y, spkIcon, X9S3_F_SRC_COORDS);
#else
  if (requiredSpeakerVolume == 0 || g_eeGeneral.beepMode == e_mode_quiet)
    LCD_ICON(BAR_VOLUME_X, BAR_Y, ICON_SPEAKER0);
  else if (requiredSpeakerVolume <= 6)
    LCD_ICON(BAR_VOLUME_X, BAR_Y, ICON_SPEAKER1);
  else if (requiredSpeakerVolume <= 12)
    LCD_ICON(BAR_VOLUME_X, BAR_Y, ICON_SPEAKER2);
  else if (requiredSpeakerVolume <= 18)
    LCD_ICON(BAR_VOLUME_X, BAR_Y, ICON_SPEAKER2);
  else
    LCD_ICON(BAR_VOLUME_X, BAR_Y, ICON_SPEAKER3);
#endif

  /* RTC time */
  if (rtcIsValid()) drawRtcTime(BAR_TIME_X, BAR_Y+1, LEFT|TIMEBLINK);

  /* The background */
  lcdDrawFilledRect(BAR_X, BAR_Y, BAR_W, BAR_H, SOLID, FILL_WHITE|GREY(12)|ROUND);

#if !defined(ST7701_S3_LCD) || defined(BOOT) || defined(SIMU)
  /* The inside of the Batt gauge */
  displayTopBarGauge(batt_icon_x+FW, GET_TXBATT_BARS(10), IS_TXBATT_WARNING());

  /* The inside of the RSSI gauge */
  if (TELEMETRY_RSSI() > 0) {
    displayTopBarGauge(batt_icon_x+5*FW, TELEMETRY_RSSI() / 10, TELEMETRY_RSSI() < g_model.rfAlarms.warning);
  }
#endif
}

void displayTimers()
{
  // Main and Second timer
  for (unsigned int i=0; i<2; i++) {
    if (g_model.timers[i].mode) {
      TimerState & timerState = timersStates[i];
      TimerData & timerData = g_model.timers[i];
      uint8_t y = TIMERS_Y + i*TIMERS_H;
      if (ZLEN(timerData.name) > 0) {
        lcdDrawSizedText(TIMERS_X, y-7, timerData.name, LEN_TIMER_NAME, SMLSIZE);
      }
      else {
        lcdDrawTextAtIndex(TIMERS_X, y-7, STR_VTMRMODES, timerData.mode, SMLSIZE);
      }
      int val = timerState.val;
      if (timerData.start && timerData.showElapsed &&
          timerData.start != timerState.val)
        val = (int)timerData.start - (int)timerState.val;
      drawTimer(TIMERS_X, y, val, TIMEHOUR|MIDSIZE|LEFT, TIMEHOUR|MIDSIZE|LEFT);
      if (timerData.persistent) {
        lcdDrawChar(TIMERS_R, y-7, 'P', SMLSIZE);
      }
      if (timerState.val < 0) {
        if (BLINK_ON_PHASE) {
          lcdDrawFilledRect(TIMERS_X-7, y-8, 60, 20);
        }
      }
    }
  }
}

void menuMainViewChannelsMonitor(event_t event)
{
  switch(event) {
    case EVT_KEY_BREAK(KEY_PAGEDN):
    case EVT_KEY_BREAK(KEY_EXIT):
      chainMenu(menuMainView);
      event = 0;
      break;
  }

  return menuChannelsView(event);
}

#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
static const char * const kStrEditHome =
#if defined(TRANSLATIONS_CN)
    "编辑首页";
#else
    "Edit Home";
#endif

void menuMainViewHomeEdit(event_t event)
{
  uint8_t layout = 0, flags = 0, zones[4] = {0};
  st7701s3GetHomeCfg(layout, flags, zones);

  enum {
    ITEM_HE_LAYOUT = 0,
    ITEM_HE_ZONE1,
    ITEM_HE_ZONE2,
    ITEM_HE_ZONE3,
    ITEM_HE_ZONE4,
    ITEM_HE_TRIMS,
    ITEM_HE_FM,
    ITEM_HE_TOP_VOLT,
    ITEM_HE_RESET,
    ITEM_HE_MAX
  };

#if defined(TRANSLATIONS_CN)
  static const char * const kTitle = "首页布局";
  static const char * const kLayouts[X9S3_HOME_LAY_COUNT] = {
    "三栏 1x3", "左大右双 1+2", "左双右大 2+1", "四格 2x2"
  };
  static const char * const kWidgets[X9S3_HW_COUNT] = {
    "空", "模型图", "计时器 1", "计时器 2", "双计时器", "通道输出",
    "油门监控", "接收电压", "信号强度", "高度计", "遥控电压", "遥测双显"
  };
  static const char * const kLblLayout  = "布局模板";
  static const char * const kLblZone[4] = { "区域 1", "区域 2", "区域 3", "区域 4" };
  static const char * const kLblTrims   = "微调滑块";
  static const char * const kLblFm      = "底部飞行模式";
  static const char * const kLblVolt    = "顶栏电压";
  static const char * const kLblReset   = "恢复默认布局";
  static const char * const kBtnReset   = "[重置]";
#else
  static const char * const kTitle = "Home Layout";
  static const char * const kLayouts[X9S3_HOME_LAY_COUNT] = {
    "3 Col 1x3", "Left 1+2", "Right 2+1", "Grid 2x2"
  };
  static const char * const kWidgets[X9S3_HW_COUNT] = {
    "Empty", "ModelBmp", "Timer 1", "Timer 2", "Timers", "Outputs",
    "Throttle", "RxBt", "RSSI", "Altitude", "TxBatt", "RxBt+Alt"
  };
  static const char * const kLblLayout  = "Layout";
  static const char * const kLblZone[4] = { "Zone 1", "Zone 2", "Zone 3", "Zone 4" };
  static const char * const kLblTrims   = "Trims";
  static const char * const kLblFm      = "Flight Mode";
  static const char * const kLblVolt    = "Top Voltage";
  static const char * const kLblReset   = "Reset Default";
  static const char * const kBtnReset   = "[Reset]";
#endif

  SUBMENU(kTitle, ITEM_HE_MAX, {
    0, 0, 0, 0,
    (layout == X9S3_HOME_LAY_2X2) ? (uint8_t)0 : HIDDEN_ROW,
    0, 0, 0, 0
  });

  const coord_t col2 = LCD_W - 10 * FW - MENUS_SCROLLBAR_WIDTH;
  bool changed = false;

  for (uint8_t i = 0; i < NUM_BODY_LINES; i++) {
    coord_t y = MENU_HEADER_HEIGHT + 1 + i * FH;
    int k = i + menuVerticalOffset;
    for (int j = 0; j <= k && j < ITEM_HE_MAX; j++) {
      if (mstate_tab[j] == HIDDEN_ROW) {
        if (++k >= ITEM_HE_MAX) break;
      }
    }
    if (k >= ITEM_HE_MAX) break;

    LcdFlags blink = (s_editMode > 0) ? (BLINK | INVERS) : INVERS;
    LcdFlags attr  = (menuVerticalPosition == k) ? blink : 0;

    switch (k) {
      case ITEM_HE_LAYOUT:
        lcdDrawTextAlignedLeft(y, kLblLayout);
        lcdDrawText(col2, y, kLayouts[layout < X9S3_HOME_LAY_COUNT ? layout : 0], attr);
        if (attr) {
          uint8_t nxt = (uint8_t)checkIncDec(event, layout, 0, X9S3_HOME_LAY_COUNT - 1, NO_INCDEC_MARKS);
          if (nxt != layout) { layout = nxt; changed = true; }
        }
        break;

      case ITEM_HE_ZONE1:
      case ITEM_HE_ZONE2:
      case ITEM_HE_ZONE3:
      case ITEM_HE_ZONE4: {
        uint8_t zi = (uint8_t)(k - ITEM_HE_ZONE1);
        lcdDrawTextAlignedLeft(y, kLblZone[zi]);
        uint8_t w = zones[zi] < X9S3_HW_COUNT ? zones[zi] : 0;
        lcdDrawText(col2, y, kWidgets[w], attr);
        if (attr) {
          uint8_t nxt = (uint8_t)checkIncDec(event, w, 0, X9S3_HW_COUNT - 1, NO_INCDEC_MARKS);
          if (nxt != w) { zones[zi] = nxt; changed = true; }
        }
        break;
      }

      case ITEM_HE_TRIMS: {
        uint8_t v = (flags & X9S3_HOME_F_TRIMS) ? 1 : 0;
        uint8_t nv = editCheckBox(v, col2, y, kLblTrims, attr, event);
        if (nv != v) {
          if (nv) flags |= X9S3_HOME_F_TRIMS; else flags &= (uint8_t)~X9S3_HOME_F_TRIMS;
          changed = true;
        }
        break;
      }

      case ITEM_HE_FM: {
        uint8_t v = (flags & X9S3_HOME_F_FM) ? 1 : 0;
        uint8_t nv = editCheckBox(v, col2, y, kLblFm, attr, event);
        if (nv != v) {
          if (nv) flags |= X9S3_HOME_F_FM; else flags &= (uint8_t)~X9S3_HOME_F_FM;
          changed = true;
        }
        break;
      }

      case ITEM_HE_TOP_VOLT: {
        uint8_t v = (flags & X9S3_HOME_F_TOP_VOLT) ? 1 : 0;
        uint8_t nv = editCheckBox(v, col2, y, kLblVolt, attr, event);
        if (nv != v) {
          if (nv) flags |= X9S3_HOME_F_TOP_VOLT; else flags &= (uint8_t)~X9S3_HOME_F_TOP_VOLT;
          changed = true;
        }
        break;
      }

      case ITEM_HE_RESET:
        lcdDrawTextAlignedLeft(y, kLblReset);
        lcdDrawText(col2, y, kBtnReset, attr);
        if (attr && event == EVT_KEY_BREAK(KEY_ENTER)) {
          s_editMode = 0;
          st7701s3ResetHomeCfg();
          AUDIO_KEY_PRESS();
        }
        break;
    }
  }

  if (changed) {
    st7701s3SetHomeCfg(layout, flags, zones, -1, true);
  }
}
#endif

void onMainViewMenu(const char * result)
{
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
  if (result == kStrEditHome) {
    pushMenu(menuMainViewHomeEdit);
    return;
  }
#endif
  if (result == STR_RESET_TIMER1) {
    timerReset(0);
  }
  else if (result == STR_RESET_TIMER2) {
    timerReset(1);
  }
#if TIMERS > 2
  else if (result == STR_RESET_TIMER3) {
    timerReset(2);
  }
#endif
  else if (result == STR_VIEW_NOTES) {
    pushModelNotes();
  }
  else if (result == STR_RESET_SUBMENU) {
    POPUP_MENU_START(onMainViewMenu, 5, STR_RESET_FLIGHT, STR_RESET_TIMER1, STR_RESET_TIMER2, STR_RESET_TIMER3, STR_RESET_TELEMETRY);
  }
  else if (result == STR_RESET_TELEMETRY) {
    telemetryReset();
  }
  else if (result == STR_RESET_FLIGHT) {
    flightReset();
  }
  else if (result == STR_STATISTICS) {
    chainMenu(menuStatisticsView);
  }
  else if (result == STR_ABOUT_US) {
    chainMenu(menuAboutView);
  }
}

void displaySwitch(coord_t x, coord_t y, int width, unsigned int index)
{
  if (SWITCH_EXISTS(index)) {
    int val = getValue(MIXSRC_FIRST_SWITCH+index);

    if (val >= 0) {
      lcdDrawSolidHorizontalLine(x, y, width);
      lcdDrawSolidHorizontalLine(x, y+2, width);
      y += 4;
      if (val > 0) {
        lcdDrawSolidHorizontalLine(x, y, width);
        lcdDrawSolidHorizontalLine(x, y+2, width);
        y += 4;
      }
    }

    lcdDrawChar(width==5 ? x+1 : x, y, 'A'+index, TINSIZE);
    y += 6;

    if (val <= 0) {
      lcdDrawSolidHorizontalLine(x, y, width);
      lcdDrawSolidHorizontalLine(x, y+2, width);
      if (val < 0) {
        lcdDrawSolidHorizontalLine(x, y+4, width);
        lcdDrawSolidHorizontalLine(x, y+6, width);
      }
    }
  }
}

void menuMainView(event_t event)
{
  static bool secondPage = false;

  switch(event) {
    case EVT_ENTRY:
      killEvents(KEY_EXIT);
      killEvents(KEY_PLUS);
      killEvents(KEY_MINUS);
      // no break

    case EVT_ENTRY_UP:
      LOAD_MODEL_BITMAP();
      break;

    case EVT_KEY_CONTEXT_MENU:
      if (modelHasNotes()) {
        POPUP_MENU_ADD_ITEM(STR_VIEW_NOTES);
      }
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
      POPUP_MENU_ADD_ITEM(kStrEditHome);
#endif
      POPUP_MENU_START(onMainViewMenu, 3, STR_RESET_SUBMENU, STR_STATISTICS, STR_ABOUT_US);
      break;

    case EVT_KEY_MODEL_MENU:
      pushMenu(menuModelSelect);
      break;

    case EVT_KEY_GENERAL_MENU:
      pushMenu(menuTabGeneral[0].menuFunc);
      break;

    case EVT_KEY_NEXT_VIEW:
      storageDirty(EE_MODEL);
      g_model.view += 1;
      if (g_model.view >= VIEW_COUNT) {
        g_model.view = 0;
        chainMenu(menuMainViewChannelsMonitor);
      }
      break;

    case EVT_KEY_TELEMETRY:
      chainMenu(menuViewTelemetry);
      break;

    case EVT_KEY_FIRST(KEY_EXIT):
#if defined(GVARS)
      if (gvarDisplayTimer > 0) {
        gvarDisplayTimer = 0;
      }
#endif
      break;

    case EVT_KEY_FIRST(KEY_PLUS):
    case EVT_KEY_FIRST(KEY_MINUS):
#if defined(ROTARY_ENCODER_NAVIGATION)
    case EVT_ROTARY_LEFT:
    case EVT_ROTARY_RIGHT:
#endif
      secondPage = !secondPage;
      break;
  }

  // Flight Mode Name
  int mode = mixerCurrentFlightMode;
  lcdDrawSizedText(PHASE_X, PHASE_Y, g_model.flightModeData[mode].name, sizeof(g_model.flightModeData[mode].name));

  // Model Name
  drawModelName(MODELNAME_X, MODELNAME_Y, g_model.header.name, g_eeGeneral.currModel, BIGSIZE);

  // Trims sliders
  displayTrims(mode);

  // Top bar
  displayTopBar();

  // Sliders (Pots / Sliders)
  drawSliders();

  lcdDrawBitmap(BITMAP_X, BITMAP_Y, modelBitmap);

  // Switches
  // Regular radio
  // -> 2 columns: one for each side
  // -> 8 slots on each side (2 columns of 4)

  uint8_t switches = switchGetMaxSwitches();
  if (getSwitchCount() > 16) {    // beware, there is a desired col/row swap in this special mode
    for (int i = 0; i < switches; ++i) {
      if (SWITCH_EXISTS(i) && !switchIsFlex(i)) {
        auto switch_display = switchGetDisplayPosition(i);
        if (g_model.view == VIEW_INPUTS) {
          coord_t x = 50 + (switch_display.row % 5) * 4 +
                      (switch_display.col == 0 ? 0 : 93) +
                      (switch_display.row < 5 ? 0 : 2);
          coord_t y = switch_display.row < 5 ? 25 : 40;
          displaySwitch(x, y, 3, i);
        } else {
          displaySwitch(17 + switch_display.row * 6,
                        25 + switch_display.col * 17, 5, i);
        }
      }
    }
  }
  else {
    coord_t shiftright = switchGetMaxRow(1) < 4 ? 20 : 0;
    for (int i = 0; i < switches; ++i) {
      if (SWITCH_EXISTS(i) && !switchIsFlex(i)) {
        auto switch_display = switchGetDisplayPosition(i);
        if (g_model.view == VIEW_INPUTS) {
          coord_t x = (switch_display.col == 0 ? 50 : 125) +
                      (switch_display.row < 4 ? 0 : 20) +
                      (switch_display.col == 0 ? 0 : shiftright);
          coord_t y = 25 + (switch_display.row % 4) * FH;
          getvalue_t val = getValue(MIXSRC_FIRST_SWITCH + i);
          getvalue_t sw =
              ((val < 0) ? 3 * i + 1 : ((val == 0) ? 3 * i + 2 : 3 * i + 3));
          drawSwitch(x, y, sw, 0, false);
        }
        else {
          displaySwitch(17 + switch_display.row * 6,
                        25 + switch_display.col * 17, 5, i);
        }
      }
    }
  }

    if (g_model.view == VIEW_TIMERS) {
    displayTimers();
  }
  else if (g_model.view == VIEW_INPUTS) {
    // Sticks
    doMainScreenGraphics();
  }
  else {
    // Logical Switches
    int sw = (secondPage && MAX_LOGICAL_SWITCHES > 32 ? 32 : 0);
    const int end = sw + 32;
    uint8_t y = 6*FH-1;
    lcdDrawText(TRIM_RH_X - TRIM_LEN/2 + 1, y, "LS");
    lcdDrawNumber(lcdLastRightPos + 1, y, sw + 1, LEFT|LEADING0, 2);
    lcdDrawText(lcdLastRightPos, y, "-");
    lcdDrawNumber(lcdLastRightPos, y, end, LEFT);
    for ( ; sw < end; ++sw) {
      const div_t qr = div(sw + 32 - end, 10);
      const uint8_t x = TRIM_RH_X - TRIM_LEN + qr.rem*5 + (qr.rem >= 5 ? 3 : 0);
      y = 13 + 11 * qr.quot;
      LogicalSwitchData * cs = lswAddress(sw);
      if (cs->func == LS_FUNC_NONE) {
        lcdDrawSolidHorizontalLine(x, y+6, 4);
        lcdDrawSolidHorizontalLine(x, y+7, 4);
      }
      else if (getSwitch(SWSRC_FIRST_LOGICAL_SWITCH+sw)) {
        lcdDrawFilledRect(x, y, 4, 8);
      }
      else {
        lcdDrawRect(x, y, 4, 8);
      }
    }
  }

#if defined(GVARS)
  if (gvarDisplayTimer > 0) {
    gvarDisplayTimer--;
    lcdDrawFilledRect(BITMAP_X, BITMAP_Y, 64, 32, SOLID, ERASE);
    lcdDrawRect(BITMAP_X, BITMAP_Y, 64, 32);
    drawStringWithIndex(BITMAP_X+FW, BITMAP_Y+FH-1, STR_GV, gvarLastChanged+1);
    lcdDrawSizedText(BITMAP_X+4*FW+FW/2, BITMAP_Y+FH-1, g_model.gvars[gvarLastChanged].name, LEN_GVAR_NAME);
    lcdDrawText(BITMAP_X+FW, BITMAP_Y+2*FH+3, "[", BOLD);
    drawGVarValue(BITMAP_X+2*FW, BITMAP_Y+2*FH+3, gvarLastChanged, GVAR_VALUE(gvarLastChanged, getGVarFlightMode(mixerCurrentFlightMode, gvarLastChanged)), LEFT|BOLD);
    lcdDrawText(lcdLastRightPos, BITMAP_Y+2*FH+3, "]", BOLD);
  }
#endif
}
