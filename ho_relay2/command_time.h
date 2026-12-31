// 帶時間的指令：`ON@<unix 毫秒>`、`update@<unix 毫秒>:{JSON}`。純 C++，電腦上可測（tools/test_command_time.cpp）。
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

const int64_t COMMAND_MAX_AGE_MS = 3000;

// 有帶時間就回傳毫秒並把 "@<時間>" 從 cmd 拿掉（"ON@123" → "ON"）；沒帶回 0、cmd 不動。
// 只認 ON 與 update，JSON 網址裡的 '@' 不會誤中。格式不對也回 0、cmd 不動，當成看不懂的指令。
static int64_t takeCommandTime(char* cmd) {
  char* at = strncmp(cmd, "ON@", 3) == 0 ? cmd + 2 : strncmp(cmd, "update@", 7) == 0 ? cmd + 6 : nullptr;
  if (!at) return 0;
  char* end;
  int64_t sentMs = strtoll(at + 1, &end, 10);
  if (sentMs <= 0 || *end != (cmd[0] == 'O' ? '\0' : ':')) return 0;
  memmove(at, end, strlen(end) + 1);
  return sentMs;
}

// 時間在未來（對方時鐘偏快）不算過期：寧可照舊執行，不可讓門關不上。
static bool commandExpired(int64_t sentMs, int64_t nowMs, bool clockTrusted) {
  return sentMs > 0 && clockTrusted && nowMs - sentMs > COMMAND_MAX_AGE_MS;
}
