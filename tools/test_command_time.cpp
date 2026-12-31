// 跑法：g++ -std=c++17 -o /tmp/t tools/test_command_time.cpp && /tmp/t
#undef NDEBUG
#include <assert.h>
#include <initializer_list>
#include <stdio.h>
#include "../ho_relay2/command_time.h"

static void take(const char* in, const char* cmd, int64_t ms) {
  char b[128];
  strcpy(b, in);
  assert(takeCommandTime(b) == ms);
  assert(strcmp(b, cmd) == 0);
}

int main() {
  const int64_t t = 1798675200000;  // 超過 32 位元
  take("ON@1798675200000", "ON", t);
  take("ON", "ON", 0);
  take("OFF", "OFF", 0);
  for (const char* bad : {"ON@", "ON@0", "ON@-5", "ON@1xyz", "ON@1 ", "update@1", "update@:{}", "update@x:{}"}) take(bad, bad, 0);
  take("update@1798675200000:{\"url\":\"https://x/a@2.bin\"}", "update:{\"url\":\"https://x/a@2.bin\"}", t);
  take("update:{\"url\":\"https://x/a@2.bin\"}", "update:{\"url\":\"https://x/a@2.bin\"}", 0);
  assert(!commandExpired(t, t + 3000, true));
  assert(commandExpired(t, t + 3001, true));
  assert(!commandExpired(t, t + 60000, false));  // 還沒校準：照舊執行
  assert(!commandExpired(t, t - 60000, true));   // 時間在未來：照舊執行
  assert(!commandExpired(0, t, true));           // 沒帶時間：照舊執行
  puts("OK");
}
