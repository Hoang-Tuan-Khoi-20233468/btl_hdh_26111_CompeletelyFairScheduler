// projecttests: chạy cả bộ kiểm thử của dự án CFS và in PASS/FAIL từng ca.
// Mỗi ca chạy một chương trình trong tiến trình con và so mã thoát với mã mong
// đợi (0 = chạy đúng, 1 = chương trình từ chối tham số sai). Ca có chuỗi mong
// đợi còn kiểm tra chương trình có in ra chuỗi đó. Ngoài ra kiểm tra rò rỉ
// trang của cả bộ: số trang trống trước và sau phải bằng nhau.
// Dòng cuối: "ALL PROJECT TESTS PASSED" nếu không ca nào FAIL.
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

#define OUTBUF 4096

static char outbuf[OUTBUF];
static int total, failed;

// 1 nếu chuỗi s (dài n byte) chứa chuỗi con sub.
static int
contains(char *s, int n, char *sub)
{
  int m = strlen(sub);

  for (int i = 0; i + m <= n; i++) {
    int j = 0;
    while (j < m && s[i + j] == sub[j])
      j++;
    if (j == m)
      return 1;
  }
  return 0;
}

// Ghi nhận kết quả một ca.
static void
record(char *name, int pass, char *why)
{
  total++;
  if (pass) {
    printf("PASS %s\n", name);
  } else {
    failed++;
    printf("FAIL %s (%s)\n", name, why);
  }
}

// Chạy argv trong tiến trình con; ca PASS nếu mã thoát bằng want. Nếu
// expect != 0 thì stdout của con được chuyển qua pipe: cha in lại và kiểm tra
// có chứa expect hay không.
static void
run_case(char *name, char **argv, char *expect, int want)
{
  int p[2];
  int len = 0;
  int st;

  if (expect && pipe(p) < 0) {
    record(name, 0, "pipe");
    return;
  }
  int pid = fork();
  if (pid < 0) {
    record(name, 0, "fork");
    return;
  }
  if (pid == 0) {
    if (expect) {
      close(1);
      dup(p[1]);
      close(p[0]);
      close(p[1]);
    }
    exec(argv[0], argv);
    fprintf(2, "projecttests: exec %s that bai\n", argv[0]);
    exit(127);
  }
  if (expect) {
    char chunk[128];
    int n;

    close(p[1]);
    while ((n = read(p[0], chunk, sizeof(chunk))) > 0) {
      write(1, chunk, n);
      if (len + n <= OUTBUF) {
        memmove(outbuf + len, chunk, n);
        len += n;
      }
    }
    close(p[0]);
  }
  wait(&st);
  if (st != want)
    record(name, 0, "ma thoat khac mong doi");
  else if (expect && !contains(outbuf, len, expect))
    record(name, 0, "thieu chuoi mong doi");
  else
    record(name, 1, "");
}

int
main(void)
{
  // Ca báo lỗi: chương trình phải từ chối tham số sai (mã thoát 1).
  char *bad_nice[] = {"schedtest", "2", "100", "0", "25", 0};
  char *bad_count[] = {"schedtest", "2", "100", "0", 0};
  char *bad_n0[] = {"schedtest", "0", 0};
  char *bad_n51[] = {"schedtest", "51", 0};
  char *bad_hog0[] = {"cfsstress", "0", 0};
  char *bad_hog61[] = {"cfsstress", "61", 0};
  char *bad_ticks0[] = {"cfsstress", "10", "0", 0};
  char *bad_limit0[] = {"cfsstress", "10", "100", "0", 0};
  char *bad_share[] = {"sharetest", "9", 0};
  char *bad_free[] = {"freetest", "xyz", 0};
  char *bad_check[] = {"schedcheck", "xyz", 0};
  // Ca chạy thật. Số hog giữ dưới mức tối đa vì projecttests cũng chiếm một
  // chỗ trong bảng NPROC = 64: 58 hog + cfsstress + thăm dò + projecttests +
  // sh + init = 63 tiến trình. Cửa sổ đo đủ dài để tiến trình thăm dò kịp
  // được chạy lần đầu sau khi mọi hog đã bắt đầu.
  char *testnice[] = {"testnice", 0};
  char *stress1[] = {"cfsstress", "1", "100", "10", 0};
  char *stress5[] = {"cfsstress", "5", "100", "10", 0};
  char *stress20[] = {"cfsstress", "20", "100", "10", 0};
  char *stress40[] = {"cfsstress", "40", "200", "10", 0};
  char *stress50[] = {"cfsstress", "50", "300", "10", 0};
  char *stress58[] = {"cfsstress", "58", "300", "10", 0};
  char *share0[] = {"sharetest", "0", 0};
  char *share1[] = {"sharetest", "1", 0};
  char *free_fork[] = {"freetest", "fork", 0};
  char *free_sbrk[] = {"freetest", "sbrk", 0};
  char *chk_fork[] = {"schedcheck", "fork_exit_wait", 0};
  char *chk_kill[] = {"schedcheck", "kill_hogs", 0};
  char *chk_sleep[] = {"schedcheck", "sleep_wakeup", 0};
  char *chk_vr[] = {"schedcheck", "vruntime_tang", 0};
  char *chk_wait[] = {"schedcheck", "wait_khong_con", 0};

  int before = freepages();

  run_case("schedtest_nice_ngoai_bien", bad_nice, 0, 1);
  run_case("schedtest_thieu_gia_tri_nice", bad_count, 0, 1);
  run_case("schedtest_N_bang_0", bad_n0, 0, 1);
  run_case("schedtest_N_bang_51", bad_n51, 0, 1);
  run_case("cfsstress_0_hog", bad_hog0, 0, 1);
  run_case("cfsstress_61_hog", bad_hog61, 0, 1);
  run_case("cfsstress_ticks_bang_0", bad_ticks0, 0, 1);
  run_case("cfsstress_limit_bang_0", bad_limit0, 0, 1);
  run_case("sharetest_kich_ban_sai", bad_share, 0, 1);
  run_case("freetest_tham_so_sai", bad_free, 0, 1);
  run_case("schedcheck_ca_khong_hop_le", bad_check, 0, 1);
  run_case("schedcheck_wait_khong_con", chk_wait, 0, 0);
  run_case("schedcheck_fork_exit_wait", chk_fork, 0, 0);
  run_case("schedcheck_sleep_wakeup", chk_sleep, 0, 0);
  run_case("schedcheck_vruntime_tang", chk_vr, 0, 0);
  run_case("schedcheck_kill_hogs", chk_kill, 0, 0);
  run_case("testnice", testnice, "ALL TESTNICE CHECKS PASSED", 0);
  run_case("cfsstress_1_hog", stress1, 0, 0);
  run_case("cfsstress_5_hog", stress5, 0, 0);
  run_case("cfsstress_20_hog", stress20, 0, 0);
  run_case("cfsstress_40_hog", stress40, 0, 0);
  run_case("cfsstress_50_hog", stress50, 0, 0);
  run_case("cfsstress_58_hog", stress58, 0, 0);
  run_case("sharetest_0_0_0_5_5_5", share0, 0, 0);
  run_case("sharetest_m5_m5_m5_0_0_0", share1, 0, 0);
  run_case("freetest_fork", free_fork, 0, 0);
  run_case("freetest_sbrk", free_sbrk, 0, 0);

  int after = freepages();
  if (before == after) {
    record("leak_check_ca_bo_test", 1, "");
  } else {
    printf("leak_check: before=%d after=%d\n", before, after);
    record("leak_check_ca_bo_test", 0, "so trang trong khac nhau");
  }

  printf("projecttests: %d ca, %d FAIL\n", total, failed);
  if (failed == 0) {
    printf("ALL PROJECT TESTS PASSED\n");
    exit(0);
  }
  printf("PROJECT TESTS FAILED\n");
  exit(1);
}
