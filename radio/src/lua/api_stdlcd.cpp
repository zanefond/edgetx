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

#define LUA_LIB

#include <cctype>
#include <cstdio>
#include "edgetx.h"
#include "lua_api.h"
#include "lua_states.h"
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
#include "st7701_s3_protocol.h"
#endif

/*luadoc
@function lcd.refresh()

Refresh the LCD screen

@status current Introduced in 2.2.0

@notice This function only works in stand-alone and telemetry scripts.
*/
static int luaLcdRefresh(lua_State *L)
{
  if (luaLcdAllowed) lcdRefresh();
  return 0;
}

/*luadoc
@function lcd.clear([color])

Clear the LCD screen

@param color (optional, only on color screens)

@status current Introduced in 2.0.0, `color` parameter introduced in 2.2.0 RC12

@notice This function only works in stand-alone and telemetry scripts.
*/
static int luaLcdClear(lua_State *L)
{
  if (luaLcdAllowed) {
    lcdClear();
  }
  return 0;
}

/*luadoc
@function lcd.resetBacklightTimeout()

Reset the backlight timeout

@status current Introduced in 2.3.6
*/
static int luaLcdResetBacklightTimeout(lua_State * L)
{
  if (!luaLcdAllowed)
    return 0;
  resetBacklightTimeout();
  return 0;
}

/*luadoc
@function lcd.drawPoint(x, y)

Draw a single pixel at (x,y) position

@param x (positive number) x position

@param y (positive number) y position

@param flags (optional) lcdflags

@notice Taranis has an LCD display width of 212 pixels and height of 64 pixels.
Position (0,0) is at top left. Y axis is negative, top line is 0,
bottom line is 63. Drawing on an existing black pixel produces white pixel (TODO check this!)

@status current Introduced in 2.0.0
*/
static int luaLcdDrawPoint(lua_State *L)
{
  if (!luaLcdAllowed)
    return 0;
  int x = luaL_checkinteger(L, 1);
  int y = luaL_checkinteger(L, 2);
  LcdFlags att = luaL_optunsigned(L, 3, 0);
  lcdDrawPoint(x, y, att);
  return 0;
}

/*luadoc
@function lcd.drawLine(x1, y1, x2, y2, pattern, flags)

Draw a straight line on LCD

@param x1,y1 (positive numbers) starting coordinate

@param x2,y2 (positive numbers) end coordinate

@param pattern SOLID or DOTTED

@param flags lcdflags

@notice If the start or the end of the line is outside the LCD dimensions, then the
whole line will not be drawn (starting from OpenTX 2.1.5)

@status current Introduced in 2.0.0, flags introduced in 2.3.6
*/
static int luaLcdDrawLine(lua_State *L)
{
  if (!luaLcdAllowed)
    return 0;
  coord_t x1 = luaL_checkunsigned(L, 1);
  coord_t y1 = luaL_checkunsigned(L, 2);
  coord_t x2 = luaL_checkunsigned(L, 3);
  coord_t y2 = luaL_checkunsigned(L, 4);
  uint8_t pat = luaL_checkunsigned(L, 5);
  LcdFlags flags = luaL_checkunsigned(L, 6);

  if (x1 > LCD_W || y1 > LCD_H || x2 > LCD_W || y2 > LCD_H)
    return 0;

  if (pat == SOLID) {
    if (x1 == x2) {
      lcdDrawSolidVerticalLine(x1, y1<y2 ? y1 : y2,  y1<y2 ? (y2-y1)+1 : (y1-y2)+1, flags);
      return 0;
    }
    else if (y1 == y2) {
      lcdDrawSolidHorizontalLine(x1<x2 ? x1 : x2, y1, x1<x2 ? (x2-x1)+1 : (x1-x2)+1, flags);
      return 0;
    }
  }

  lcdDrawLine(x1, y1, x2, y2, pat, flags);
  return 0;
}

/*luadoc
@function lcd.getLastPos()

Returns the rightmost x position from previous output

@retval number (integer) x position

@notice Only available on Taranis

@notice For added clarity, it is recommended to use lcd.getLastRightPos()

@status current Introduced in 2.0.0
*/

/*luadoc
@function lcd.getLastRightPos()

Returns the rightest x position from previous drawtext or drawNumber output

@retval number (integer) x position

@notice Only available on Taranis

@notice This is strictly equivalent to former lcd.getLastPos()

@status current Introduced in 2.2.0
*/

static int luaLcdGetLastPos(lua_State *L)
{
  lua_pushinteger(L, lcdLastRightPos);
  return 1;
}

/*luadoc
@function lcd.getLastLeftPos()

Returns the leftmost x position from previous drawtext or drawNumber output

@retval number (integer) x position

@notice Only available on Taranis

@status current Introduced in 2.2.0
*/
static int luaLcdGetLeftPos(lua_State *L)
{
  lua_pushinteger(L, lcdLastLeftPos);
  return 1;
}

/*luadoc
@function lcd.drawText(x, y, text [, flags])

Draw a text beginning at (x,y)

@param x,y (positive numbers) starting coordinate

@param text (string) text to display

@param flags (unsigned number) drawing flags. All values can be
combined together using the + character. ie BLINK + DBLSIZE.
See the [Appendix](../appendix/fonts.md) for available characters in each font set.
 * `0 or not specified` normal font
 * `XXLSIZE` jumbo sized font
 * `DBLSIZE` double size font
 * `MIDSIZE` mid sized font
 * `SMLSIZE` small font
 * `INVERS` inverted display
 * `BLINK` blinking text
 * `SHADOWED` Horus only, apply a shadow effect

@status current Introduced in 2.0.0, `SHADOWED` introduced in 2.2.1
*/
static int luaLcdDrawText(lua_State *L)
{
  if (!luaLcdAllowed)
    return 0;
  int x = luaL_checkinteger(L, 1);
  int y = luaL_checkinteger(L, 2);
  const char * s = luaL_checkstring(L, 3);
  unsigned int att = luaL_optunsigned(L, 4, 0);
  lcdDrawText(x, y, s, att);
  return 0;
}

/*luadoc
@function lcd.drawTimer(x, y, value [, flags])

Display a value formatted as time at (x,y)

@param x,y (positive numbers) starting coordinate

@param value (number) time in seconds

@param flags (unsigned number) drawing flags:
 * `0 or not specified` normal representation (minutes and seconds)
 * `TIMEHOUR` display hours
 * other general LCD flag also apply
 * `SHADOWED` Horus only, apply a shadow effect

@status current Introduced in 2.0.0,  `SHADOWED` introduced in 2.2.1
*/
static int luaLcdDrawTimer(lua_State *L)
{
  if (!luaLcdAllowed)
    return 0;
  int x = luaL_checkinteger(L, 1);
  int y = luaL_checkinteger(L, 2);
  int seconds = luaL_checkinteger(L, 3);
  unsigned int att = luaL_optunsigned(L, 4, 0);
  drawTimer(x, y, seconds, att|LEFT, att);
  return 0;
}

/*luadoc
@function lcd.drawNumber(x, y, value [, flags])

Display a number at (x,y)

@param x,y (positive numbers) starting coordinate

@param value (number) value to display

@param flags (unsigned number) drawing flags:
 * `0 or not specified` display with no decimal (like abs())
 * `PREC1` display with one decimal place (number 386 is displayed as 38.6)
 * `PREC2` display with tow decimal places (number 386 is displayed as 3.86)
 * other general LCD flag also apply
 * `SHADOWED` Horus only, apply a shadow effect

@status current Introduced in 2.0.0,  `SHADOWED` introduced in 2.2.1
*/
static int luaLcdDrawNumber(lua_State *L)
{
  if (!luaLcdAllowed)
    return 0;
  int x = luaL_checkinteger(L, 1);
  int y = luaL_checkinteger(L, 2);
  int val = luaL_checkinteger(L, 3);
  unsigned int att = luaL_optunsigned(L, 4, 0);
  lcdDrawNumber(x, y, val, att);
  return 0;
}

/*luadoc
@function lcd.drawChannel(x, y, source, flags)

Display a telemetry value at (x,y)

@param x,y (positive numbers) starting coordinate

@param source can be a source identifier (number) or a source name (string).
See getValue()

@param flags (unsigned number) drawing flags

@status current Introduced in 2.0.6, changed in 2.1.0 (only telemetry sources are valid)
*/
static int luaLcdDrawChannel(lua_State *L)
{
  if (!luaLcdAllowed)
    return 0;
  int x = luaL_checkinteger(L, 1);
  int y = luaL_checkinteger(L, 2);
  int channel = -1;
  if (lua_isnumber(L, 3)) {
    channel = luaL_checkinteger(L, 3);
  }
  else {
    const char * what = luaL_checkstring(L, 3);
    LuaField field;
    bool found = luaFindFieldByName(what, field);
    if (found) {
      channel = field.id;
    }
  }
  unsigned int att = luaL_optunsigned(L, 4, 0);
  getvalue_t value = getValue(channel);
  drawSensorCustomValue(x, y, (channel-MIXSRC_FIRST_TELEM)/3, value, att);
  return 0;
}

/*luadoc
@function lcd.drawSwitch(x, y, switch, flags)

Draw a text representation of switch at (x,y)

@param x,y (positive numbers) starting coordinate

@param switch (number) number of switch to display, negative number
displays negated switch

@param flags (unsigned number) drawing flags, only SMLSIZE, BLINK and INVERS.

@status current Introduced in 2.0.0
*/
static int luaLcdDrawSwitch(lua_State *L)
{
  if (!luaLcdAllowed)
    return 0;
  int x = luaL_checkinteger(L, 1);
  int y = luaL_checkinteger(L, 2);
  int s = luaL_checkinteger(L, 3);
  unsigned int att = luaL_optunsigned(L, 4, 0);
  drawSwitch(x, y, s, att);
  return 0;
}

/*luadoc
@function lcd.drawSource(x, y, source [, flags])

Displays the name of the corresponding input as defined by the source at (x,y)

@param x,y (positive numbers) starting coordinate

@param source (number) source index

@param flags (unsigned number) drawing flags

@status current Introduced in 2.0.0
*/
static int luaLcdDrawSource(lua_State *L)
{
  if (!luaLcdAllowed)
    return 0;
  int x = luaL_checkinteger(L, 1);
  int y = luaL_checkinteger(L, 2);
  int s = luaL_checkinteger(L, 3);
  unsigned int att = luaL_optunsigned(L, 4, 0);
  drawSource(x, y, s, att);
  return 0;
}

/*luadoc
@function lcd.drawPixmap(x, y, name)

Draw a bitmap at (x,y)

@param x,y (positive numbers) starting coordinates

@param name (string) full path to the bitmap on SD card (i.e. “/IMAGES/test.bmp”)

@notice Maximum image size is [display width / 2] x [display height] pixels.

@status current Introduced in 2.0.0
*/
static int luaLcdDrawPixmap(lua_State *L)
{
  if (!luaLcdAllowed)
    return 0;
  int x = luaL_checkinteger(L, 1);
  int y = luaL_checkinteger(L, 2);
  const char * filename = luaL_checkstring(L, 3);

  uint8_t bitmap[BITMAP_BUFFER_SIZE(LCD_W/2, LCD_H)]; // width max is LCD_W/2 pixels for saving stack and avoid a malloc here
  if (lcdLoadBitmap(bitmap, filename, LCD_W/2, LCD_H)) {
    lcdDrawBitmap(x, y, bitmap);
  }

  return 0;
}

/*luadoc
@function lcd.drawRectangle(x, y, w, h [, flags [, t]])

Draw a rectangle from top left corner (x,y) of specified width and height

@param x,y (positive numbers) top left corner position

@param w (number) width in pixels

@param h (number) height in pixels

@param flags (unsigned number) drawing flags

@param t (number) thickness in pixels, defaults to 1 (only on Horus)

@status current Introduced in 2.0.0, changed in 2.2.0
*/
static int luaLcdDrawRectangle(lua_State *L)
{
  if (!luaLcdAllowed)
    return 0;
  int x = luaL_checkinteger(L, 1);
  int y = luaL_checkinteger(L, 2);
  int w = luaL_checkinteger(L, 3);
  int h = luaL_checkinteger(L, 4);
  unsigned int flags = luaL_optunsigned(L, 5, 0);
#if defined(PCBHORUS)
  unsigned int t = luaL_optunsigned(L, 6, 1);
  lcdDrawRect(x, y, w, h, t, 0xff, flags);
#else
  lcdDrawRect(x, y, w, h, 0xff, flags);
#endif
  return 0;
}

/*luadoc
@function lcd.drawFilledRectangle(x, y, w, h [, flags])

Draw a solid rectangle from top left corner (x,y) of specified width and height

@param x,y (positive numbers) top left corner position

@param w (number) width in pixels

@param h (number) height in pixels

@param flags (unsigned number) drawing flags

@status current Introduced in 2.0.0
*/
static int luaLcdDrawFilledRectangle(lua_State *L)
{
  if (!luaLcdAllowed)
    return 0;
  int x = luaL_checkinteger(L, 1);
  int y = luaL_checkinteger(L, 2);
  int w = luaL_checkinteger(L, 3);
  int h = luaL_checkinteger(L, 4);
  unsigned int flags = luaL_optunsigned(L, 5, 0);
  lcdDrawFilledRect(x, y, w, h, SOLID, flags);
  return 0;
}


/*luadoc
@function lcd.drawGauge(x, y, w, h, fill, maxfill [, flags])

Draw a simple gauge that is filled based upon fill value

@param x,y (positive numbers) top left corner position

@param w (number) width in pixels

@param h (number) height in pixels

@param fill (number) amount of fill to apply

@param maxfill (number) total value of fill

@param flags (unsigned number) drawing flags

@status current Introduced in 2.0.0, changed in 2.2.0
*/
static int luaLcdDrawGauge(lua_State *L)
{
  if (!luaLcdAllowed)
    return 0;
  int x = luaL_checkinteger(L, 1);
  int y = luaL_checkinteger(L, 2);
  int w = luaL_checkinteger(L, 3);
  int h = luaL_checkinteger(L, 4);
  int num = luaL_checkinteger(L, 5);
  int den = luaL_checkinteger(L, 6);
  unsigned int flags = luaL_optunsigned(L, 7, 0);
#if defined(PCBHORUS)
  lcdDrawRect(x, y, w, h, 1, 0xff, flags);
#else
  lcdDrawRect(x, y, w, h, 0xff, flags);
#endif
  uint8_t len = limit((uint8_t)0, uint8_t(((w-2)*num + den/2) / den), uint8_t(w-2));
  if (len > 0) lcdDrawSolidFilledRect(x+1, y+1, len, h-2, flags);
  return 0;
}


/*luadoc
@function lcd.drawScreenTitle(title, page, pages)

Draw a title bar

@param title (string) text for the title

@param page (number) page number

@param pages (number) total number of pages. Only used as indicator on
the right side of title bar. (i.e. idx=2, cnt=5, display `2/5`)

@notice Only available on Taranis

@status current Introduced in 2.0.0
*/
static int luaLcdDrawScreenTitle(lua_State *L)
{
  if (!luaLcdAllowed)
    return 0;
  const char * str = luaL_checkstring(L, 1);
  int idx = luaL_checkinteger(L, 2);
  int cnt = luaL_checkinteger(L, 3);

  if (cnt) drawScreenIndex(idx-1, cnt, 0);
#if LCD_DEPTH > 1
  lcdDrawFilledRect(0, 0, LCD_W, FH, SOLID, FILL_WHITE|GREY_DEFAULT);
#endif
  title(str);

  return 0;
}

/*luadoc
@function lcd.drawCombobox(x, y, w, list, idx [, flags])

Draw a combo box

@param x,y (positive numbers) top left corner position

@param w (number) width of combo box in pixels

@param list (table) combo box elements, each element is a string

@param idx (integer) index of entry to highlight

@param flags (unsigned number) drawing flags, the flags can not be combined:
 * `BLINK` combo box is expanded
 * `INVERS` combo box collapsed, text inversed
 * `0 or not present` combo box collapsed, text normal

@notice Only available on Taranis

@status current Introduced in 2.0.0
*/
static int luaLcdDrawCombobox(lua_State *L)
{
  if (!luaLcdAllowed)
    return 0;
  int x = luaL_checkinteger(L, 1);
  int y = luaL_checkinteger(L, 2);
  int w = luaL_checkinteger(L, 3);
  luaL_checktype(L, 4, LUA_TTABLE);
  int count = luaL_len(L, 4);  /* get size of table */
  int idx = luaL_checkinteger(L, 5);
  unsigned int flags = luaL_optunsigned(L, 6, 0);
  if (idx >= count) {
    // TODO error
  }
  if (flags & BLINK) {
    lcdDrawFilledRect(x, y, w-9, count*9+2, SOLID, ERASE);
    lcdDrawRect(x, y, w-9, count*9+2);
    for (int i=0; i<count; i++) {
      lua_rawgeti(L, 4, i+1);
      const char * item = luaL_checkstring(L, -1);
      lcdDrawText(x+2, y+2+9*i, item, 0);
      lua_pop(L, 1);
    }
    lcdDrawFilledRect(x+1, y+1+9*idx, w-11, 9);
    lcdDrawFilledRect(x+w-10, y, 10, 11, SOLID, ERASE);
    lcdDrawRect(x+w-10, y, 10, 11);
  }
  else if (flags & INVERS) {
    lcdDrawFilledRect(x, y, w, 11);
    lcdDrawFilledRect(x+w-9, y+1, 8, 9, SOLID, ERASE);
    lua_rawgeti(L, 4, idx+1);
    const char * item = luaL_checkstring(L, -1);
    lcdDrawText(x+2, y+2, item, INVERS);
    lua_pop(L, 1);
  }
  else {
    lcdDrawFilledRect(x, y, w, 11, SOLID, ERASE);
    lcdDrawRect(x, y, w, 11);
    lcdDrawFilledRect(x+w-10, y+1, 9, 9, SOLID);
    lua_rawgeti(L, 4, idx+1);
    const char * item = luaL_checkstring(L, -1);
    lcdDrawText(x+2, y+2, item, 0);
    lua_pop(L, 1);
  }

  lcdDrawSolidHorizontalLine(x+w-8, y+3, 6);
  lcdDrawSolidHorizontalLine(x+w-8, y+5, 6);
  lcdDrawSolidHorizontalLine(x+w-8, y+7, 6);

  return 0;
}

// ---- ST7701S + ESP32-S3 4.58" 904x276 16色全彩高清绘图扩展 API ----
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
static inline int hdClampInt(int v, int lo, int hi)
{
  return (v < lo) ? lo : ((v > hi) ? hi : v);
}
#endif

static int luaLcdHdInfo(lua_State *L)
{
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
  lua_pushinteger(L, X9S3_HD_W);
  lua_pushinteger(L, X9S3_HD_H);
  lua_pushinteger(L, 16);
  lua_pushinteger(L, st7701s3GetThemeId());
  return 4;
#else
  lua_pushnil(L);
  return 1;
#endif
}

static int luaLcdHdBegin(lua_State *L)
{
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
  if (!luaLcdAllowed) return 0;
  int palId = hdClampInt(luaL_optinteger(L, 1, 0), 0, X9S3_HD_PAL_COUNT - 1);
  int bgCol = luaL_optinteger(L, 2, 0) & 0x0F;
  lcdClear();
  st7701s3QueueHdBegin((uint8_t)palId, (uint8_t)bgCol);
#else
  (void)L;
#endif
  return 0;
}

static int luaLcdHdPalette(lua_State *L)
{
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
  if (!luaLcdAllowed) return 0;
  luaL_checktype(L, 1, LUA_TTABLE);
  uint16_t pal[16] = {0};
  for (int i = 0; i < 16; i++) {
    lua_rawgeti(L, 1, i + 1);
    uint32_t c = (uint32_t)luaL_optinteger(L, -1, 0);
    lua_pop(L, 1);
    pal[i] = (uint16_t)(((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x001F));
  }
  st7701s3QueuePalette(pal);
#else
  (void)L;
#endif
  return 0;
}

static int luaLcdHdFillRect(lua_State *L)
{
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
  if (!luaLcdAllowed) return 0;
  int16_t x = (int16_t)luaL_checkinteger(L, 1);
  int16_t y = (int16_t)luaL_checkinteger(L, 2);
  int16_t w = (int16_t)luaL_checkinteger(L, 3);
  int16_t h = (int16_t)luaL_checkinteger(L, 4);
  uint8_t col = (uint8_t)(luaL_checkinteger(L, 5) & 0x0F);
  st7701s3QueueHdPrim(X9S3_PRIM_FILL_RECT, col, x, y, w, h);
#else
  (void)L;
#endif
  return 0;
}

static int luaLcdHdRect(lua_State *L)
{
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
  if (!luaLcdAllowed) return 0;
  int16_t x = (int16_t)luaL_checkinteger(L, 1);
  int16_t y = (int16_t)luaL_checkinteger(L, 2);
  int16_t w = (int16_t)luaL_checkinteger(L, 3);
  int16_t h = (int16_t)luaL_checkinteger(L, 4);
  uint8_t col = (uint8_t)(luaL_checkinteger(L, 5) & 0x0F);
  uint8_t thick = (uint8_t)hdClampInt(luaL_optinteger(L, 6, 2), 1, 12);
  st7701s3QueueHdPrim(X9S3_PRIM_RECT, col, x, y, w, h, thick);
#else
  (void)L;
#endif
  return 0;
}

static int luaLcdHdRoundRect(lua_State *L)
{
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
  if (!luaLcdAllowed) return 0;
  int16_t x = (int16_t)luaL_checkinteger(L, 1);
  int16_t y = (int16_t)luaL_checkinteger(L, 2);
  int16_t w = (int16_t)luaL_checkinteger(L, 3);
  int16_t h = (int16_t)luaL_checkinteger(L, 4);
  uint8_t r = (uint8_t)hdClampInt(luaL_checkinteger(L, 5), 0, 64);
  uint8_t col = (uint8_t)(luaL_checkinteger(L, 6) & 0x0F);
  uint8_t filled = lua_isnoneornil(L, 7) ? 1 : (lua_toboolean(L, 7) ? 1 : 0);
  uint8_t thick = (uint8_t)hdClampInt(luaL_optinteger(L, 8, 2), 1, 12);
  st7701s3QueueHdPrim(X9S3_PRIM_ROUND_RECT, col, x, y, w, h, r, filled, thick);
#else
  (void)L;
#endif
  return 0;
}

static int luaLcdHdLine(lua_State *L)
{
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
  if (!luaLcdAllowed) return 0;
  int16_t x0 = (int16_t)luaL_checkinteger(L, 1);
  int16_t y0 = (int16_t)luaL_checkinteger(L, 2);
  int16_t x1 = (int16_t)luaL_checkinteger(L, 3);
  int16_t y1 = (int16_t)luaL_checkinteger(L, 4);
  uint8_t col = (uint8_t)(luaL_checkinteger(L, 5) & 0x0F);
  uint8_t thick = (uint8_t)hdClampInt(luaL_optinteger(L, 6, 2), 1, 12);
  st7701s3QueueHdPrim(X9S3_PRIM_LINE, col, x0, y0, x1, y1, thick);
#else
  (void)L;
#endif
  return 0;
}

static int luaLcdHdCircle(lua_State *L)
{
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
  if (!luaLcdAllowed) return 0;
  int16_t cx = (int16_t)luaL_checkinteger(L, 1);
  int16_t cy = (int16_t)luaL_checkinteger(L, 2);
  int16_t r  = (int16_t)luaL_checkinteger(L, 3);
  uint8_t col = (uint8_t)(luaL_checkinteger(L, 4) & 0x0F);
  uint8_t filled = lua_isnoneornil(L, 5) ? 0 : (lua_toboolean(L, 5) ? 1 : 0);
  uint8_t thick = (uint8_t)hdClampInt(luaL_optinteger(L, 6, 2), 1, 12);
  st7701s3QueueHdPrim(X9S3_PRIM_CIRCLE, col, cx, cy, r, 0, filled, thick);
#else
  (void)L;
#endif
  return 0;
}

static int luaLcdHdArc(lua_State *L)
{
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
  if (!luaLcdAllowed) return 0;
  int16_t cx = (int16_t)luaL_checkinteger(L, 1);
  int16_t cy = (int16_t)luaL_checkinteger(L, 2);
  int16_t r  = (int16_t)luaL_checkinteger(L, 3);
  int16_t thick = (int16_t)hdClampInt(luaL_checkinteger(L, 4), 1, 40);
  int startDeg = ((luaL_checkinteger(L, 5) % 360) + 360) % 360;
  int sweepDeg = hdClampInt(luaL_checkinteger(L, 6), 0, 360);
  uint8_t col = (uint8_t)(luaL_checkinteger(L, 7) & 0x0F);
  st7701s3QueueHdPrim(X9S3_PRIM_ARC, col, cx, cy, r, thick,
                      (uint8_t)(startDeg / 2), (uint8_t)(sweepDeg / 2));
#else
  (void)L;
#endif
  return 0;
}

static int luaLcdHdBar(lua_State *L)
{
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
  if (!luaLcdAllowed) return 0;
  int16_t x = (int16_t)luaL_checkinteger(L, 1);
  int16_t y = (int16_t)luaL_checkinteger(L, 2);
  int16_t w = (int16_t)luaL_checkinteger(L, 3);
  int16_t h = (int16_t)luaL_checkinteger(L, 4);
  int pct = luaL_checkinteger(L, 5);
  uint8_t fg = (uint8_t)(luaL_checkinteger(L, 6) & 0x0F);
  uint8_t bg = (uint8_t)(luaL_optinteger(L, 7, 2) & 0x0F);
  uint8_t flags = (uint8_t)(luaL_optinteger(L, 8, 4) & 0xFF);
  uint8_t encPct;
  if (flags & X9S3_BAR_BIPOLAR) {
    encPct = (uint8_t)(hdClampInt(pct, -100, 100) + 100);
  } else {
    encPct = (uint8_t)hdClampInt(pct, 0, 100);
  }
  st7701s3QueueHdPrim(X9S3_PRIM_BAR, fg, x, y, w, h, bg, encPct, flags);
#else
  (void)L;
#endif
  return 0;
}

static int luaLcdHdTri(lua_State *L)
{
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
  if (!luaLcdAllowed) return 0;
  int16_t cx = (int16_t)luaL_checkinteger(L, 1);
  int16_t cy = (int16_t)luaL_checkinteger(L, 2);
  int16_t size = (int16_t)luaL_checkinteger(L, 3);
  int16_t ang = (int16_t)(((luaL_checkinteger(L, 4) % 360) + 360) % 360);
  uint8_t col = (uint8_t)(luaL_checkinteger(L, 5) & 0x0F);
  uint8_t filled = lua_isnoneornil(L, 6) ? 1 : (lua_toboolean(L, 6) ? 1 : 0);
  st7701s3QueueHdPrim(X9S3_PRIM_TRI, col, cx, cy, size, ang, filled);
#else
  (void)L;
#endif
  return 0;
}

static int luaLcdHdHorizon(lua_State *L)
{
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
  if (!luaLcdAllowed) return 0;
  int16_t x = (int16_t)luaL_checkinteger(L, 1);
  int16_t y = (int16_t)luaL_checkinteger(L, 2);
  int16_t w = (int16_t)luaL_checkinteger(L, 3);
  int16_t h = (int16_t)luaL_checkinteger(L, 4);
  int pitch = hdClampInt(luaL_checkinteger(L, 5), -90, 90);
  int roll  = hdClampInt(luaL_checkinteger(L, 6), -180, 180);
  uint8_t skyCol  = (uint8_t)(luaL_optinteger(L, 7, 7) & 0x0F);
  uint8_t gndCol  = (uint8_t)(luaL_optinteger(L, 8, 9) & 0x0F);
  uint8_t lineCol = (uint8_t)(luaL_optinteger(L, 9, 5) & 0x0F);
  uint8_t wingCol = (uint8_t)(luaL_optinteger(L, 10, 12) & 0x0F);
  st7701s3QueueHdPrim(X9S3_PRIM_HORIZON,
                      (uint8_t)(skyCol | (gndCol << 4)),
                      x, y, w, h,
                      (uint8_t)(pitch + 90),
                      (uint8_t)(roll / 2 + 90),
                      (uint8_t)(lineCol | (wingCol << 4)));
#else
  (void)L;
#endif
  return 0;
}

static int luaLcdHdText(lua_State *L)
{
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
  if (!luaLcdAllowed) return 0;
  int16_t x = (int16_t)luaL_checkinteger(L, 1);
  int16_t y = (int16_t)luaL_checkinteger(L, 2);
  size_t len = 0;
  const char * str = luaL_checklstring(L, 3, &len);
  uint8_t col = (uint8_t)(luaL_checkinteger(L, 4) & 0x0F);
  uint8_t sz  = (uint8_t)hdClampInt(luaL_optinteger(L, 5, 0), 0, 4);
  uint8_t al  = (uint8_t)hdClampInt(luaL_optinteger(L, 6, 0), 0, 2);
  uint8_t flags = (uint8_t)(X9S3_MAKE_SIZE(sz) | X9S3_MAKE_ALIGN(al));
  st7701s3QueueHdText(x, y, str, (uint8_t)(len > 90 ? 90 : len), flags, col);
#else
  (void)L;
#endif
  return 0;
}

static int luaLcdHdPolyline(lua_State *L)
{
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
  if (!luaLcdAllowed) return 0;
  luaL_checktype(L, 1, LUA_TTABLE);
  uint8_t col   = (uint8_t)(luaL_checkinteger(L, 2) & 0x0F);
  uint8_t thick = (uint8_t)hdClampInt(luaL_optinteger(L, 3, 2), 1, 8);
  uint8_t flags = (uint8_t)(luaL_optinteger(L, 4, 0) & 0xFF);
  int maxPts = (int)(lua_rawlen(L, 1) / 2);
  int count  = lua_isnoneornil(L, 5) ? maxPts : (int)luaL_checkinteger(L, 5);
  if (count > maxPts) count = maxPts;
  if (count > X9S3_POLY_MAX_PTS) count = X9S3_POLY_MAX_PTS;
  if (count < 2) return 0;

  int16_t xy[X9S3_POLY_MAX_PTS * 2];
  for (int i = 0; i < count; i++) {
    lua_rawgeti(L, 1, i * 2 + 1);
    xy[i * 2] = (int16_t)luaL_optinteger(L, -1, 0);
    lua_pop(L, 1);
    lua_rawgeti(L, 1, i * 2 + 2);
    xy[i * 2 + 1] = (int16_t)luaL_optinteger(L, -1, 0);
    lua_pop(L, 1);
  }
  st7701s3QueueHdPolyline(xy, (uint8_t)count, col, thick, flags);
#else
  (void)L;
#endif
  return 0;
}

static int luaLcdHdMapView(lua_State *L)
{
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
  if (!luaLcdAllowed) return 0;
  int16_t x     = (int16_t)luaL_checkinteger(L, 1);
  int16_t y     = (int16_t)luaL_checkinteger(L, 2);
  int16_t w     = (int16_t)luaL_checkinteger(L, 3);
  int16_t h     = (int16_t)luaL_checkinteger(L, 4);
  double lat    = (double)luaL_checknumber(L, 5);
  double lon    = (double)luaL_checknumber(L, 6);
  uint8_t zoom  = (uint8_t)hdClampInt(luaL_optinteger(L, 7, 15), 0, 20);
  uint8_t layer = (uint8_t)hdClampInt(luaL_optinteger(L, 8, 0), 0, 3);
  uint8_t flags = (uint8_t)(luaL_optinteger(L, 9, 0) & 0xFF);
  bool resync   = lua_toboolean(L, 10) != 0;

  uint8_t effZ = zoom, effL = layer, cached = 0, total = 0;
  st7701s3QueueMapView(x, y, w, h, lat, lon, zoom, layer, flags, resync,
                       &effZ, &effL, &cached, &total);
  lua_pushinteger(L, effZ);
  lua_pushinteger(L, effL);
  lua_pushinteger(L, cached);
  lua_pushinteger(L, total);
  return 4;
#else
  (void)L;
  return 0;
#endif
}

static int luaLcdHdMapInfo(lua_State *L)
{
#if defined(ST7701_S3_LCD) && !defined(BOOT) && !defined(SIMU)
  uint8_t layerIdx = (uint8_t)hdClampInt(luaL_optinteger(L, 1, 0), 0, 3);
  uint8_t layerCnt = 0, zMin = 0, zMax = 0, layerCrs = 0;
  double cLat = 0.0, cLon = 0.0;
  char layerName[13] = {0};
  bool loaded = st7701s3GetMapInfo(layerIdx, &layerCnt, &zMin, &zMax,
                                   &cLat, &cLon, layerName, &layerCrs);
  lua_pushboolean(L, loaded ? 1 : 0);
  lua_pushinteger(L, layerCnt);
  lua_pushinteger(L, zMin);
  lua_pushinteger(L, zMax);
  lua_pushnumber(L, (lua_Number)cLat);
  lua_pushnumber(L, (lua_Number)cLon);
  lua_pushstring(L, layerName);
  lua_pushinteger(L, layerCrs);
  return 8;
#else
  (void)L;
  lua_pushboolean(L, 0);
  return 1;
#endif
}

extern "C" {
LROT_BEGIN(lcdlib, NULL, 0)
  LROT_FUNCENTRY( refresh, luaLcdRefresh )
  LROT_FUNCENTRY( clear, luaLcdClear )
  LROT_FUNCENTRY( resetBacklightTimeout, luaLcdResetBacklightTimeout )
  LROT_FUNCENTRY( drawPoint, luaLcdDrawPoint )
  LROT_FUNCENTRY( drawLine, luaLcdDrawLine )
  LROT_FUNCENTRY( drawRectangle, luaLcdDrawRectangle )
  LROT_FUNCENTRY( drawFilledRectangle, luaLcdDrawFilledRectangle )
  LROT_FUNCENTRY( drawText, luaLcdDrawText )
  LROT_FUNCENTRY( drawTimer, luaLcdDrawTimer )
  LROT_FUNCENTRY( drawNumber, luaLcdDrawNumber )
  LROT_FUNCENTRY( drawChannel, luaLcdDrawChannel )
  LROT_FUNCENTRY( drawSwitch, luaLcdDrawSwitch )
  LROT_FUNCENTRY( drawSource, luaLcdDrawSource )
  LROT_FUNCENTRY( drawGauge, luaLcdDrawGauge )
  LROT_FUNCENTRY( getLastPos, luaLcdGetLastPos )
  LROT_FUNCENTRY( getLastRightPos, luaLcdGetLastPos )
  LROT_FUNCENTRY( getLastLeftPos, luaLcdGetLeftPos )
  LROT_FUNCENTRY( drawPixmap, luaLcdDrawPixmap )
  LROT_FUNCENTRY( drawScreenTitle, luaLcdDrawScreenTitle )
  LROT_FUNCENTRY( drawCombobox, luaLcdDrawCombobox )
  LROT_FUNCENTRY( hdInfo, luaLcdHdInfo )
  LROT_FUNCENTRY( hdBegin, luaLcdHdBegin )
  LROT_FUNCENTRY( hdPalette, luaLcdHdPalette )
  LROT_FUNCENTRY( hdFillRect, luaLcdHdFillRect )
  LROT_FUNCENTRY( hdRect, luaLcdHdRect )
  LROT_FUNCENTRY( hdRoundRect, luaLcdHdRoundRect )
  LROT_FUNCENTRY( hdLine, luaLcdHdLine )
  LROT_FUNCENTRY( hdCircle, luaLcdHdCircle )
  LROT_FUNCENTRY( hdArc, luaLcdHdArc )
  LROT_FUNCENTRY( hdBar, luaLcdHdBar )
  LROT_FUNCENTRY( hdTri, luaLcdHdTri )
  LROT_FUNCENTRY( hdHorizon, luaLcdHdHorizon )
  LROT_FUNCENTRY( hdText, luaLcdHdText )
  LROT_FUNCENTRY( hdPolyline, luaLcdHdPolyline )
  LROT_FUNCENTRY( hdMapView, luaLcdHdMapView )
  LROT_FUNCENTRY( hdMapInfo, luaLcdHdMapInfo )
LROT_END(lcdlib, NULL, 0)

LROT_BEGIN(bitmaplib, NULL, 0)
LROT_END(bitmaplib, NULL, 0)

LUALIB_API int luaopen_bitmap(lua_State * L) {
  return 0;
}
}
