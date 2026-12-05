#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

struct result {
  int nice;
  uint64 vr_start;
  uint64 vr_end;
  uint64 delta_vr;
  int ticks;
};

static void
check_setnice(int nice_val, int expected_ret, const char *desc)
{
  int ret = setnice(nice_val);
  if (ret == expected_ret) {
    printf("[PASS] %s: setnice(%d) -> %d\n", desc, nice_val, ret);
  } else {
    printf("[FAIL] %s: setnice(%d) -> ky vong %d, nhan %d\n", desc, nice_val,
           expected_ret, ret);
    exit(1);
  }
}

static void
cpu_work(int loops)
{
  volatile int x = 0;
  for (int i = 0; i < loops; i++) {
    x += i;
  }
  (void)x;
}

// Ca 1: Kiem tra bien system call setnice
static void
test_setnice_bounds(void)
{
  printf("=== 1. KIEM TRA BIEN SYSTEM CALL SETNICE ===\n");
  check_setnice(-25, -1, "Nho hon bien duoi (-25)");
  check_setnice(-21, -1, "Sat ngoai bien duoi (-21)");
  check_setnice(20, -1, "Sat ngoai bien tren (20)");
  check_setnice(100, -1, "Lon hon bien tren (100)");

  check_setnice(-20, 0, "Tai bien duoi hop le (-20)");
  check_setnice(19, 0, "Tai bien tren hop le (19)");
  check_setnice(0, 0, "Gia tri mac dinh (0)");
  check_setnice(-10, 0, "Gia tri uu tien cao (-10)");
  check_setnice(10, 0, "Gia tri uu tien thap (10)");

  setnice(0);
}

// Ca 2: Do delta_vruntime (khong phu thuoc gia tri nen vruntime)
static void
test_delta_vruntime_scaling(void)
{
  printf("\n=== 2. KIEM TRA DELTA_VRUNTIME (-10 vs 0 vs +10) ===\n");

  int nices[3] = {-10, 0, 10};
  int res_pipe[3][2];
  int start_pipe[2];

  if (pipe(start_pipe) < 0) {
    printf("[FAIL] Khong tao duoc start_pipe\n");
    exit(1);
  }

  for (int i = 0; i < 3; i++) {
    if (pipe(res_pipe[i]) < 0) {
      printf("[FAIL] Khong tao duoc res_pipe[%d]\n", i);
      exit(1);
    }

    int pid = fork();
    if (pid < 0) {
      printf("[FAIL] fork that bai\n");
      exit(1);
    }

    if (pid == 0) {
      close(start_pipe[1]);
      close(res_pipe[i][0]);

      if (setnice(nices[i]) < 0) {
        exit(1);
      }

      // Cho tin hieu xuat phat dong thoi tu tien trinh cha
      char go;
      if (read(start_pipe[0], &go, 1) != 1) {
        exit(1);
      }
      close(start_pipe[0]);

      // Do moc vruntime truoc va sau khi chay -> loai bo gia tri nen
      int t0 = uptime();
      uint64 vr0 = getvruntime();
      cpu_work(150000000);
      uint64 vr1 = getvruntime();
      int t1 = uptime();

      struct result r;
      r.nice = nices[i];
      r.vr_start = vr0;
      r.vr_end = vr1;
      r.delta_vr = (vr1 >= vr0) ? (vr1 - vr0) : 0;
      r.ticks = t1 - t0;

      write(res_pipe[i][1], &r, sizeof(r));
      close(res_pipe[i][1]);
      exit(0);
    }

    close(res_pipe[i][1]);
  }

  close(start_pipe[0]);
  // Phat tin hieu cho ca 3 tien trinh con chay cung luc
  if (write(start_pipe[1], "GGG", 3) != 3) {
    printf("[FAIL] Gui tin hieu xuat phat that bai\n");
    exit(1);
  }
  close(start_pipe[1]);

  struct result r[3];
  for (int i = 0; i < 3; i++) {
    if (read(res_pipe[i][0], &r[i], sizeof(r[i])) != sizeof(r[i])) {
      printf("[FAIL] Loi doc ket qua tu con %d\n", i);
      exit(1);
    }
    close(res_pipe[i][0]);
    wait(0);
  }

  for (int i = 0; i < 3; i++) {
    printf("  -> nice = %d: vr_start = %lu, vr_end = %lu, delta_vr = %lu "
           "(ticks = %d)\n",
           r[i].nice, r[i].vr_start, r[i].vr_end, r[i].delta_vr, r[i].ticks);
  }

  // Kiem tra don dieu va thu tu delta_vruntime: nice -10 < nice 0 < nice +10
  if (r[0].delta_vr > 0 && r[0].delta_vr < r[1].delta_vr &&
      r[1].delta_vr < r[2].delta_vr) {
    printf("[PASS] delta_vruntime tang dung thu tu: %lu < %lu < %lu\n",
           r[0].delta_vr, r[1].delta_vr, r[2].delta_vr);
  } else {
    printf("[FAIL] Thu tu delta_vruntime khong hop le (%lu, %lu, %lu)\n",
           r[0].delta_vr, r[1].delta_vr, r[2].delta_vr);
    exit(1);
  }
}

// Ca 3: Kiem tra Sleeper Adjustment (tien trinh ngu day khong duoc giu
// vruntime qua thap so voi mat bang chung)
static void
test_sleeper_adjustment(void)
{
  printf("\n=== 3. KIEM TRA SLEEPER ADJUSTMENT ===\n");

  int sleeper_pipe[2], hog_pipe[2], stop_pipe[2];
  if (pipe(sleeper_pipe) < 0 || pipe(hog_pipe) < 0 || pipe(stop_pipe) < 0) {
    printf("[FAIL] Khong tao duoc pipe cho sleeper test\n");
    exit(1);
  }

  // Tien trinh 1 (CPU hog): chay lien tuc de day min_vruntime cua he thong len
  int hog_pid = fork();
  if (hog_pid == 0) {
    close(hog_pipe[0]);
    close(stop_pipe[1]);
    close(sleeper_pipe[0]);
    close(sleeper_pipe[1]);

    setnice(0);
    // Chay khoang ~30 ticks de keo mat bang vruntime tang cao
    int t_start = uptime();
    while (uptime() - t_start < 30) {
      cpu_work(5000000);
    }

    uint64 hog_vr = getvruntime();
    write(hog_pipe[1], &hog_vr, sizeof(hog_vr));
    close(hog_pipe[1]);

    // Tiep tuc giu CPU cho den khi sleeper thuc day xong
    char dummy;
    read(stop_pipe[0], &dummy, 1);
    close(stop_pipe[0]);
    exit(0);
  }

  // Tien trinh 2 (Sleeper): di ngu 25 ticks trong luc hog dang chay
  int sleeper_pid = fork();
  if (sleeper_pid == 0) {
    close(sleeper_pipe[0]);
    close(hog_pipe[0]);
    close(hog_pipe[1]);
    close(stop_pipe[0]);
    close(stop_pipe[1]);

    setnice(0);
    uint64 vr_before_sleep = getvruntime();

    // Ngu 25 ticks -> khi thuc day trong wakeup(), vruntime phai duoc keo len
    pause(25);

    uint64 vr_after_wake = getvruntime();
    uint64 data[2] = {vr_before_sleep, vr_after_wake};
    write(sleeper_pipe[1], data, sizeof(data));
    close(sleeper_pipe[1]);
    exit(0);
  }

  close(hog_pipe[1]);
  close(sleeper_pipe[1]);
  close(stop_pipe[0]);

  uint64 hog_vr = 0;
  uint64 sleeper_data[2] = {0, 0};

  if (read(sleeper_pipe[0], sleeper_data, sizeof(sleeper_data)) !=
          sizeof(sleeper_data) ||
      read(hog_pipe[0], &hog_vr, sizeof(hog_vr)) != sizeof(hog_vr)) {
    printf("[FAIL] Loi doc du lieu sleeper test\n");
    exit(1);
  }

  // Cho phep hog ket thuc
  write(stop_pipe[1], "X", 1);
  close(stop_pipe[1]);
  close(hog_pipe[0]);
  close(sleeper_pipe[0]);

  wait(0);
  wait(0);

  uint64 vr_before = sleeper_data[0];
  uint64 vr_wake = sleeper_data[1];
  // SLEEPER_BONUS = 1024, cong them sai so ~6 ticks lech thoi diem doc pipe giua 2 tien trinh
  uint64 max_bonus = 8ULL * 1024ULL;

  printf("  -> Sleeper truoc khi ngu: vr = %lu\n", vr_before);
  printf("  -> Sleeper sau khi day:   vr = %lu\n", vr_wake);
  printf("  -> CPU hog cung thoi diem: vr = %lu\n", hog_vr);

  // Kiem tra:
  // 1) vr_wake phai tang len so voi vr_before (chung to wakeup da keo vruntime)
  // 2) vr_wake khong duoc tut lai qua xa so voi hog_vr (chenh lech <= max_bonus)
  if (vr_wake > vr_before && (hog_vr <= vr_wake + max_bonus)) {
    printf("[PASS] Sleeper adjustment hoat dong dung (vruntime duoc keo sat "
           "mat bang chung)\n");
  } else {
    printf("[FAIL] Sleeper adjustment sai: vr_wake=%lu qua thap so voi "
           "hog_vr=%lu\n",
           vr_wake, hog_vr);
    exit(1);
  }
}

int
main(int argc, char *argv[])
{
  test_setnice_bounds();
  test_delta_vruntime_scaling();
  test_sleeper_adjustment();

  printf("\nALL TESTNICE CHECKS PASSED!\n");
  exit(0);
}