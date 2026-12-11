// schedcheck: các kiểm tra nhỏ cho bộ lập lịch và vòng đời tiến trình.
// Dùng: schedcheck <ca>, với <ca> là một trong:
//   fork_exit_wait  40 tiến trình con thoát ngay; cha thu hồi đủ, wait() cuối trả -1
//   kill_hogs       20 tiến trình ngốn CPU bị kill; cha thu hồi đủ, không rò rỉ trang
//   sleep_wakeup    20 tiến trình ngủ 5 tick đều được đánh thức và thu hồi đúng hạn
//   vruntime_tang   vruntime của chính tiến trình tăng sau khi chạy tính toán
//   wait_khong_con  wait() khi không có tiến trình con phải trả -1
// Thoát với mã 0 nếu PASS, mã 1 nếu FAIL hoặc ca không hợp lệ.
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

#define NFORK          40
#define NHOG           20
#define NSLEEP         20
#define SLEEP_TICKS    5
#define MAX_WAKE_TICKS 100

// In lý do thất bại, trả về 1 (mã thoát FAIL).
static int
fail(char *msg)
{
  printf("schedcheck: %s\n", msg);
  return 1;
}

static int
fork_exit_wait(void)
{
  int forked = 0, reaped = 0;

  for (int i = 0; i < NFORK; i++) {
    int pid = fork();
    if (pid < 0)
      break;
    if (pid == 0)
      exit(0);
    forked++;
  }
  while (wait(0) > 0)
    reaped++;
  if (forked != NFORK)
    return fail("khong tao du tien trinh con");
  if (reaped != forked)
    return fail("thu hoi khong du tien trinh con");
  if (wait(0) != -1)
    return fail("wait() khi het con phai tra -1");
  return 0;
}

static int
kill_hogs(void)
{
  int pids[NHOG];
  int forked = 0, reaped = 0, bad = 0;
  int before = freepages();

  for (int i = 0; i < NHOG; i++) {
    int pid = fork();
    if (pid < 0)
      break;
    if (pid == 0) {
      for (;;)
        ;
    }
    pids[forked++] = pid;
  }
  pause(5); // cho các tiến trình ngốn CPU chạy một lúc rồi mới kill
  for (int i = 0; i < forked; i++) {
    if (kill(pids[i]) < 0)
      bad = 1;
  }
  while (wait(0) > 0)
    reaped++;
  if (forked != NHOG)
    return fail("khong tao du tien trinh ngon CPU");
  if (bad)
    return fail("kill that bai");
  if (reaped != forked)
    return fail("thu hoi khong du tien trinh bi kill");
  if (freepages() != before)
    return fail("so trang trong thay doi (ro ri)");
  return 0;
}

static int
sleep_wakeup(void)
{
  int forked = 0, reaped = 0;
  int start = uptime();

  for (int i = 0; i < NSLEEP; i++) {
    int pid = fork();
    if (pid < 0)
      break;
    if (pid == 0) {
      pause(SLEEP_TICKS);
      exit(0);
    }
    forked++;
  }
  while (wait(0) > 0)
    reaped++;
  int elapsed = uptime() - start;
  if (forked != NSLEEP)
    return fail("khong tao du tien trinh ngu");
  if (reaped != forked)
    return fail("thu hoi khong du tien trinh ngu");
  if (elapsed < SLEEP_TICKS)
    return fail("tien trinh ngu day som hon yeu cau");
  if (elapsed > MAX_WAKE_TICKS)
    return fail("tien trinh ngu day qua tre (co the mat danh thuc)");
  return 0;
}

static int
vruntime_tang(void)
{
  uint64 before = getvruntime();
  int end = uptime() + 5;
  volatile int x = 0;

  while (uptime() < end) {
    for (int i = 0; i < 1000; i++)
      x += i;
  }
  (void)x;
  uint64 after = getvruntime();
  if (after <= before)
    return fail("vruntime khong tang sau khi chay tinh toan");
  return 0;
}

static int
wait_khong_con(void)
{
  if (wait(0) != -1)
    return fail("wait() khong co con phai tra -1");
  return 0;
}

int
main(int argc, char *argv[])
{
  if (argc != 2) {
    fprintf(2, "usage: schedcheck <ca>\n");
    exit(1);
  }
  if (strcmp(argv[1], "fork_exit_wait") == 0)
    exit(fork_exit_wait());
  if (strcmp(argv[1], "kill_hogs") == 0)
    exit(kill_hogs());
  if (strcmp(argv[1], "sleep_wakeup") == 0)
    exit(sleep_wakeup());
  if (strcmp(argv[1], "vruntime_tang") == 0)
    exit(vruntime_tang());
  if (strcmp(argv[1], "wait_khong_con") == 0)
    exit(wait_khong_con());
  fprintf(2, "schedcheck: ca khong hop le: %s\n", argv[1]);
  exit(1);
}
