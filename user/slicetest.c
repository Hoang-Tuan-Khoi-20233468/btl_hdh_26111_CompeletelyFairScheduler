// slicetest: kiểm tra target latency và minimum granularity của CFS.
// Đo số tick liên tục một tiến trình chạy trên CPU trước khi bị nhường:
//   - Kịch bản 1 (ít tiến trình): mỗi tiến trình được cấp time_slice lớn hơn
//     minimum granularity và nằm trong ngưỡng target latency.
//   - Kịch bản 2 (nhiều tiến trình): time_slice co về minimum granularity
//     (không bị cướp quyền ngay sau 1 tick, và nhỏ hơn kịch bản ít tiến trình).
// Hoạt động đúng ở cả CPUS=1 và CPUS=4.
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

#define PROBE_PROCS    6
#define TARGET_TICKS   80
#define MINGRAN_TICKS  100
#define SPIN_ITERS     2000
#define MIN_SAMPLES    5
#define TARGET_MIN_X10 30
#define TARGET_MAX_X10 120
#define GRAN_MIN_X10   18
#define GRAN_MAX_X10   32

struct burst_stat {
  int samples;
  int sum_burst;
  int min_burst;
  int max_burst;
};

static void
busy_spin(void)
{
  volatile int x = 0;

  for (int i = 0; i < SPIN_ITERS; i++)
    x += i;
  (void)x;
}

// Ước lượng số CPU đang hoạt động dựa trên getrqstats() khi có PROBE_PROCS
// tiến trình con ngốn CPU cùng tiến trình cha đang chạy.
static int
detect_ncpu(void)
{
  int go[2];
  int forked = 0;

  if (pipe(go) < 0)
    return 1;

  for (int i = 0; i < PROBE_PROCS; i++) {
    int pid = fork();
    if (pid < 0)
      break;
    if (pid == 0) {
      int end = 0;

      close(go[1]);
      if (read(go[0], &end, sizeof(end)) != sizeof(end))
        exit(1);
      close(go[0]);
      setnice(0);
      while (uptime() < end)
        busy_spin();
      exit(0);
    }
    forked++;
  }

  int end = uptime() + 12;
  for (int i = 0; i < forked; i++)
    write(go[1], &end, sizeof(end));
  close(go[1]);
  close(go[0]);

  pause(3);

  int max_nr = 0;
  for (int i = 0; i < 6; i++) {
    int nr = 0;
    uint64 lw = 0;

    if (getrqstats(&nr, &lw) == 0 && nr > max_nr)
      max_nr = nr;
    pause(1);
  }

  for (int i = 0; i < forked; i++)
    wait(0);

  // Tổng số tiến trình đang hoạt động (không ngủ) tại thời điểm gọi getrqstats
  // là forked + 1 (gồm cả cha), nên số CPU ~ (forked + 1) - nr_running.
  int ncpu = (forked + 1) - max_nr;
  if (ncpu < 1)
    ncpu = 1;
  if (ncpu > 8)
    ncpu = 8;
  return ncpu;
}

// Chạy tiến trình con đo độ dài các đợt chạy liên tục (ticks) trước khi bị
// nhường CPU cho đến mốc end.
static void
measure_child(int go_fd, int res_fd)
{
  int end = 0;

  if (read(go_fd, &end, sizeof(end)) != sizeof(end))
    exit(1);
  close(go_fd);

  setnice(0);

  struct burst_stat st;
  st.samples = 0;
  st.sum_burst = 0;
  st.min_burst = 1000000;
  st.max_burst = 0;

  int prev = uptime();
  int burst = 1;
  int seen_first_gap = 0;

  while (1) {
    int t = uptime();
    if (t >= end)
      break;
    if (t == prev) {
      busy_spin();
      continue;
    }
    int dt = t - prev;
    if (dt == 1) {
      burst++;
    } else {
      // dt >= 2: vừa bị nhường CPU rồi được chọn chạy lại.
      // Bỏ qua đợt đầu tiên vì chưa chắc bắt đầu từ đầu time_slice.
      if (seen_first_gap) {
        st.samples++;
        st.sum_burst += burst;
        if (burst < st.min_burst)
          st.min_burst = burst;
        if (burst > st.max_burst)
          st.max_burst = burst;
      } else {
        seen_first_gap = 1;
      }
      burst = 1;
    }
    prev = t;
  }

  write(res_fd, &st, sizeof(st));
  close(res_fd);
  exit(0);
}

// Chạy một kịch bản với nprocs tiến trình ngốn CPU trong duration ticks.
// Trả về 0 nếu thu thập thành công, -1 nếu lỗi.
static int
run_scenario(const char *name, int nprocs, int duration, int *out_samples,
             int *out_avg_x10, int *out_min, int *out_max)
{
  int go[2];
  int res[2];
  int forked = 0;

  if (pipe(go) < 0 || pipe(res) < 0) {
    printf("FAIL %s (pipe)\n", name);
    return -1;
  }

  for (int i = 0; i < nprocs; i++) {
    int pid = fork();
    if (pid < 0)
      break;
    if (pid == 0) {
      close(go[1]);
      close(res[0]);
      measure_child(go[0], res[1]);
    }
    forked++;
  }

  int end = uptime() + duration;
  for (int i = 0; i < forked; i++)
    write(go[1], &end, sizeof(end));
  close(go[1]);
  close(go[0]);
  close(res[1]);

  int total_samples = 0;
  int total_burst = 0;
  int min_b = 1000000;
  int max_b = 0;
  int got = 0;
  struct burst_stat st;

  while (got < forked && read(res[0], &st, sizeof(st)) == sizeof(st)) {
    total_samples += st.samples;
    total_burst += st.sum_burst;
    if (st.samples > 0) {
      if (st.min_burst < min_b)
        min_b = st.min_burst;
      if (st.max_burst > max_b)
        max_b = st.max_burst;
    }
    got++;
  }
  close(res[0]);

  for (int i = 0; i < forked; i++)
    wait(0);

  if (forked < nprocs || got < nprocs || total_samples < MIN_SAMPLES) {
    printf("FAIL %s (forked=%d/%d got=%d samples=%d)\n", name, forked, nprocs,
           got, total_samples);
    return -1;
  }

  int avg_x10 = (total_burst * 10) / total_samples;
  printf("slicetest %s: nprocs=%d samples=%d avg=%d.%d min=%d max=%d ticks\n",
         name, nprocs, total_samples, avg_x10 / 10, avg_x10 % 10, min_b, max_b);

  *out_samples = total_samples;
  *out_avg_x10 = avg_x10;
  *out_min = min_b;
  *out_max = max_b;
  return 0;
}

int
main(void)
{
  int ncpu = detect_ncpu();
  int n_target = ncpu + 2;
  int n_mingran = ncpu + 10;

  int t_samples = 0, t_avg_x10 = 0, t_min = 0, t_max = 0;
  int g_samples = 0, g_avg_x10 = 0, g_min = 0, g_max = 0;
  int ok = 1;

  printf("slicetest: detected ncpu=%d (target n=%d, mingran n=%d)\n", ncpu,
         n_target, n_mingran);

  if (run_scenario("target_latency", n_target, TARGET_TICKS, &t_samples,
                   &t_avg_x10, &t_min, &t_max) < 0) {
    ok = 0;
  } else if (t_avg_x10 < TARGET_MIN_X10 || t_avg_x10 > TARGET_MAX_X10) {
    printf("FAIL target_latency: avg=%d.%d ngoai khoang [%d.%d, %d.%d]\n",
           t_avg_x10 / 10, t_avg_x10 % 10, TARGET_MIN_X10 / 10,
           TARGET_MIN_X10 % 10, TARGET_MAX_X10 / 10, TARGET_MAX_X10 % 10);
    ok = 0;
  } else {
    printf("PASS target_latency (avg=%d.%d ticks)\n", t_avg_x10 / 10,
           t_avg_x10 % 10);
  }

  if (run_scenario("min_granularity", n_mingran, MINGRAN_TICKS, &g_samples,
                   &g_avg_x10, &g_min, &g_max) < 0) {
    ok = 0;
  } else if (g_avg_x10 < GRAN_MIN_X10 || g_avg_x10 > GRAN_MAX_X10) {
    printf("FAIL min_granularity: avg=%d.%d ngoai khoang [%d.%d, %d.%d]\n",
           g_avg_x10 / 10, g_avg_x10 % 10, GRAN_MIN_X10 / 10, GRAN_MIN_X10 % 10,
           GRAN_MAX_X10 / 10, GRAN_MAX_X10 % 10);
    ok = 0;
  } else {
    printf("PASS min_granularity (avg=%d.%d ticks)\n", g_avg_x10 / 10,
           g_avg_x10 % 10);
  }

  if (ok && t_avg_x10 <= g_avg_x10) {
    printf("FAIL slice_scaling: target=%d.%d <= mingran=%d.%d\n",
           t_avg_x10 / 10, t_avg_x10 % 10, g_avg_x10 / 10, g_avg_x10 % 10);
    ok = 0;
  } else if (ok) {
    printf("PASS slice_scaling (target %d.%d > mingran %d.%d)\n",
           t_avg_x10 / 10, t_avg_x10 % 10, g_avg_x10 / 10, g_avg_x10 % 10);
  }

  if (ok) {
    printf("ALL SLICETEST CHECKS PASSED\n");
    exit(0);
  }
  printf("SLICETEST FAILED\n");
  exit(1);
}
