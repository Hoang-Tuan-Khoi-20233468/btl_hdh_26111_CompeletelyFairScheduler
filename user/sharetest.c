// sharetest: kiểm tra CPU được chia theo tỉ lệ trọng số của nice (PASS/FAIL).
// Mỗi kịch bản tạo vài tiến trình ngốn CPU với nice khác nhau, cùng chạy trong
// một khoảng thời gian; đếm số vòng lặp của từng tiến trình rồi so phần CPU
// thực tế với phần kỳ vọng theo trọng số. Chỉ có ý nghĩa khi số tiến trình lớn
// hơn số CPU (các kịch bản dùng 6 tiến trình nên hợp lệ với CPUS = 1 đến 4).
// Thoát với mã 0 nếu mọi kịch bản PASS, mã 1 nếu có kịch bản FAIL.
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

#define NSCEN    2
#define MAXN     6
#define DURATION 200 // tick
#define TOL_PM                                                                 \
  50 // sai số tối đa của phần CPU mỗi tiến trình: 5.0% (phần nghìn)

// Bảng trọng số theo nice từ -20 đến 19, phải trùng bảng trong kernel/proc.c.
static const int prio_to_weight[40] = {
  88761, 71755, 56483, 46273, 36291, 29154, 23254, 18705, 14949, 11916,
  9548,  7620,  6100,  4904,  3906,  3121,  2501,  1991,  1586,  1277,
  1024,  820,   655,   526,   423,   335,   272,   215,   172,   137,
  110,   87,    70,    56,    45,    36,    29,    23,    18,    15};

struct scenario {
  char *name;
  int n;
  int nice[MAXN];
};

static struct scenario scen[NSCEN] = {
  {"share_0_0_0_5_5_5", 6, {0, 0, 0, 5, 5, 5}},
  {"share_m5_m5_m5_0_0_0", 6, {-5, -5, -5, 0, 0, 0}},
};

struct result {
  int idx;
  int count;
};

// Chạy vòng lặp tính toán đến khi uptime() >= end, trả về số vòng.
static int
spin(int end)
{
  volatile int x = 0;
  int count = 0;

  while (uptime() < end) {
    for (int i = 0; i < 1000; i++)
      x += i;
    count++;
  }
  (void)x;
  return count;
}

static int
abs_int(int x)
{
  return x < 0 ? -x : x;
}

// Chạy một kịch bản, trả về 1 nếu PASS.
static int
run_scenario(struct scenario *s)
{
  int fds[2];
  int count[MAXN];
  int forked = 0, got = 0;
  int wsum = 0, total = 0, maxerr = 0;
  struct result tmp;

  if (pipe(fds) < 0) {
    printf("FAIL %s (pipe)\n", s->name);
    return 0;
  }
  for (int i = 0; i < s->n; i++)
    wsum += prio_to_weight[s->nice[i] + 20];

  // Mọi tiến trình dừng cùng một thời điểm nên cùng khoảng đo.
  int end = uptime() + DURATION;
  for (int i = 0; i < s->n; i++) {
    int pid = fork();
    if (pid < 0)
      break;
    if (pid == 0) {
      struct result me;

      close(fds[0]);
      if (setnice(s->nice[i]) < 0)
        exit(1);
      me.idx = i;
      me.count = spin(end);
      write(fds[1], &me, sizeof(me));
      exit(0);
    }
    forked++;
  }

  close(fds[1]);
  while (got < forked && read(fds[0], &tmp, sizeof(tmp)) == sizeof(tmp)) {
    count[tmp.idx] = tmp.count;
    got++;
  }
  close(fds[0]);
  for (int i = 0; i < forked; i++)
    wait(0);

  if (forked < s->n || got < s->n) {
    printf("FAIL %s (forked=%d, nhan duoc ket qua=%d)\n", s->name, forked, got);
    return 0;
  }
  for (int i = 0; i < s->n; i++)
    total += count[i];
  if (total == 0) {
    printf("FAIL %s (khong co vong lap nao)\n", s->name);
    return 0;
  }
  for (int i = 0; i < s->n; i++) {
    int want_pm = (int)((long)prio_to_weight[s->nice[i] + 20] * 1000 / wsum);
    int got_pm = (int)((long)count[i] * 1000 / total);
    int err = abs_int(got_pm - want_pm);
    if (err > maxerr)
      maxerr = err;
  }
  if (maxerr <= TOL_PM) {
    printf("PASS %s sai so lon nhat %d.%d%%\n", s->name, maxerr / 10,
           maxerr % 10);
    return 1;
  }
  printf("FAIL %s sai so lon nhat %d.%d%% (gioi han %d.%d%%)\n", s->name,
         maxerr / 10, maxerr % 10, TOL_PM / 10, TOL_PM % 10);
  return 0;
}

int
main(int argc, char *argv[])
{
  int ok = 1;
  int only = -1;

  if (argc > 1) {
    only = atoi(argv[1]);
    if (only < 0 || only >= NSCEN) {
      fprintf(2, "usage: sharetest [kich ban 0..%d]\n", NSCEN - 1);
      exit(1);
    }
  }
  for (int i = 0; i < NSCEN; i++) {
    if (only >= 0 && i != only)
      continue;
    ok &= run_scenario(&scen[i]);
  }
  exit(ok ? 0 : 1);
}
