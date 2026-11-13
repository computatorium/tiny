#ifndef CONFIG_H
#define CONFIG_H

#define TITLE            "clock"
#define WIDTH            144
#define HEIGHT           176
#define MIN_WIDTH        128
#define MIN_HEIGHT       128
#define DECORATED        0
#define RESIZABLE        1
#define ALWAYS_ON_TOP    0
#define DARK_TITLEBAR    1

#define FONT_SIZE        8
#define PADDING          8
#define HEADER_GAP       8

#define BACKGROUND       0x101010u
#define FOREGROUND       0xeeeeeeu
#define TICK_COLOR       0x999999u
#define HOUR_TICK_COLOR  0xeeeeeeu
#define HOUR_COLOR       0xeeeeeeu
#define MINUTE_COLOR     0xeeeeeeu
#define SECOND_COLOR     0xff4040u

#define SHOW_ANALOG      1
#define SHOW_TIME        1
#define SHOW_DATE        1
#define SHOW_SECONDS     1
#define SMOOTH_SECONDS   0
#define FPS              30

#define TIME_FORMAT      "%H:%M:%S"
#define DATE_FORMAT      "%a %b %d"

#define TICK_COUNT       60
#define HOUR_EVERY       5
#define TICK_LENGTH      .035
#define HOUR_TICK_LENGTH .09
#define TICK_WIDTH       1
#define HOUR_TICK_WIDTH  1
#define HOUR_LENGTH      .52
#define HOUR_TAIL        0
#define HOUR_WIDTH       2
#define MINUTE_LENGTH    .76
#define MINUTE_TAIL      0
#define MINUTE_WIDTH     1
#define SECOND_LENGTH    .88
#define SECOND_TAIL      .08
#define SECOND_WIDTH     1
#define HUB_RADIUS       2
#define ROUND_CAPS       1

#define QUIT_KEY         'q'

#endif
