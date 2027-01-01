/* app.h - state and commands between the QML shell and the worker thread. */
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum {
  VU_CMD_TEST = 1, VU_CMD_HOME = 2, VU_CMD_SEARCH = 3, VU_CMD_HISTORY = 4,
  VU_CMD_OPEN_ITEM = 5, VU_CMD_OPEN_SUGGESTION = 6, VU_CMD_BACK = 7, VU_CMD_PLAY = 8,
  VU_CMD_TOGGLE = 9, VU_CMD_STOP = 10, VU_CMD_SEEK = 11, VU_CMD_CLEAR_CACHE = 12,
  VU_CMD_RESERVED_13 = 13, VU_CMD_REFRESH_LOG = 14, VU_CMD_GOTO = 15,
  VU_CMD_CLEAR_HISTORY = 16, VU_CMD_RETRY = 17,
  VU_CMD_SIGN_IN = 18, VU_CMD_SIGN_OUT = 19, VU_CMD_CANCEL_SIGNIN = 20, VU_CMD_OPEN_DEVICE = 21,
  VU_CMD_CC = 22, VU_CMD_OPEN_CHANNEL = 28, VU_CMD_LOAD_MORE = 29
};

enum { VU_SCREEN_HOME = 0, VU_SCREEN_DETAIL, VU_SCREEN_PLAYER, VU_SCREEN_SETTINGS };

typedef struct {
  int screen;
  int connected;
  int playing;
  int paused;
  int media_seq;
  int seek_seq;
  int64_t seek_ms;
  char status[300];
  char warning[300];
  char server[64];
  char username[64];
  char home_json[48000];
  char detail_json[48000];
  char player_json[2400];
  char settings_json[1400];
  char cover_url[420];
  char log_text[2800];
} app_view;

void app_start(void);
void app_stop(void);
void app_submit(int what, int value, const char *server, const char *user, const char *pass, const char *search);
void app_view_copy(app_view *out);
void app_media_progress(int64_t pos_ms, int64_t dur_ms, int finished, const char *err_msg);

#ifdef __cplusplus
}
#endif
