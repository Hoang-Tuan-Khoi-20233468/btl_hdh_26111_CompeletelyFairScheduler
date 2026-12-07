// cfsinfo: in trạng thái hàng đợi CFS và các tiến trình (cho gỡ lỗi và demo).
// Mẹo demo: chạy "cfsstress 20 300 10 &" rồi gõ cfsinfo trong lúc các hog đang chạy.
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

int
main(void)
{
  int n = cfsinfo();

  printf("cfsinfo: nr_running=%d\n", n);
  exit(0);
}
