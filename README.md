# btl_hdh_26111_CompeletelyFairScheduler
# CFS cho xv6-riscv

Bài tập lớn môn Hệ điều hành [mã lớp], đề #12: Completely Fair
Scheduler.

## Thành viên
| Họ tên | MSSV | Vai trò |
|---|---|---|
| Nguyễn Đình Sơn | 20233620 | Thiết kế CFS, vruntime và trọng số nice, setnice, testnice, getrqstats |
| Hoàng Mạnh Cường | 20233292 | Cây đỏ-đen, scheduler dùng cây, time slice, CI, slicetest |
| Hoàng Tuấn Khôi | 20233468 | Bộ kiểm thử (projecttests), đo lường, cfsinfo, nhường CPU khi thức dậy |

## Mục tiêu
Thay scheduler round-robin của xv6-riscv bằng CFS (chọn process
có vruntime nhỏ nhất, hàng đợi RUNNABLE dùng cây đỏ-đen).

## Liên kết
- Quản lý tiến độ: https://trello.com/invite/b/6ada1161535927772786eb13/ATTI63f2db75f7999c026ee08d270ae61ee0ACC71179/26111-cfs-xv6
- Thiết kế (Figma): https://www.figma.com/board/cly03pvkT3ury8yGiv1NSZ/CFS-xv6---Thi%E1%BA%BFt-k%E1%BA%BF?node-id=0-1&t=cDjm5uoyz1qmr3hk-1
- Ghi chú đọc mã lập lịch: docs/scheduler-notes.md

## Phiên bản xv6 gốc
c787f03, nguồn: https://github.com/mit-pdos/xv6-riscv
Các commit trước tag này thuộc lịch sử gốc của xv6, không phải đóng góp của nhóm.
   Xem riêng việc của nhóm: `git log --oneline base-xv6..main` và `git shortlog -sn base-xv6..main`
## Cách build và chạy

Yêu cầu: Ubuntu 24.04 (hoặc tương đương), QEMU và bộ biên dịch chéo RISC-V.

1. Cài công cụ:
sudo apt update
sudo apt install -y git build-essential gcc-riscv64-linux-gnu binutils-riscv64-linux-gnu qemu-system-misc expect clang-format python3

2. Lấy mã nguồn đúng bản đã nộp (kernel ở commit 968a433):

git clone https://github.com/khoikz25/btl_hdh_26111_CompeletelyFairScheduler
cd btl_hdh_26111_CompeletelyFairScheduler
git checkout report-final

3. Build và chạy xv6 với CFS (thoát QEMU bằng Ctrl-A rồi X):

make qemu CPUS=1 # một CPU
make qemu CPUS=4 # bốn CPU


## Kiểm thử

Trong xv6 (sau khi `make qemu`):
- `projecttests`: bộ kiểm thử 32 ca, in PASS hoặc FAIL từng ca.
- `usertests -q` và `grind`: kiểm thử hồi quy của xv6 gốc.

Chạy tự động `projecttests` ở CPUS=1 và CPUS=4 (khoảng 7 phút, cần `expect`):

make test


Kiểm thử cây đỏ-đen trên máy chủ (không cần QEMU) nằm trong job `rbtree-unit-test` của `.github/workflows/test.yml`.

## Chạy từng chương trình trong xv6

| Lệnh | Mục đích |
| --- | --- |
| `schedtest 2 100 -5 0` | Hai tiến trình nice -5 và 0 chạy 100 tick; in phần CPU của từng tiến trình (khoảng 75% và 25%) |
| `sharetest 0` và `sharetest 1` | Hai kịch bản 6 tiến trình với nice khác nhau, so với tỷ lệ trọng số |
| `cfsstress 50 300 10 &` | 50 tiến trình ngốn CPU ở nền; đo độ trễ thức dậy của một tiến trình thăm dò |
| `cfsinfo` | In bảng hàng đợi CFS và từng tiến trình (gõ ngay sau `cfsstress` ở nền) |
| `testnice` | Kiểm tra `setnice`, `delta_vruntime`, sleeper adjustment |
| `slicetest` | Kiểm tra target latency và minimum granularity |
| `freetest` | Kiểm tra rò rỉ trang sau fork và sbrk |

Chỉ chạy một phiên QEMU tại một thời điểm khi đo hiệu năng.

## Đo lường

`python3 tests/bench_sched.py -h` liệt kê các lệnh đo (`nice`, `stress`, `run`, `compare`). Số liệu thô nằm trong thư mục `results/`.

## Cấu trúc thư mục

- `kernel/`: nhân xv6 có CFS (`proc.c`, `rbtree.c`, `sysproc.c`, ...)
- `user/`: chương trình người dùng và bộ kiểm thử
- `tests/`: unit test cây đỏ-đen và script đo `bench_sched.py`
- `ci/`, `.github/workflows/`: script và quy trình kiểm thử tự động
- `docs/`: tài liệu thiết kế (`cfs_design.md`) và ghi chú đọc mã
- `results/`: số liệu đo

## Phiên bản

- Tag `base-xv6` (commit c787f03): xv6 gốc của MIT.
- Tag `report-final`: bản nộp cuối.

## Cấu trúc thư mục
- kernel/: mã nguồn kernel (phần nhóm sửa nằm chủ yếu ở proc.c,
  proc.h, trap.c)
- user/: chương trình người dùng và test
- docs/: ghi chú, sơ đồ

## Quy ước làm việc
Không push thẳng lên main. Mỗi việc làm trên một nhánh riêng (ví dụ feature/vruntime, docs/figma), xong thì tạo Pull Request cho một bạn khác xem trước khi gộp. Làm vậy tránh một người làm hỏng bản xv6 đang chạy được của cả nhóm.
Chỉ gộp khi build được và usertests không tệ hơn baseline. Quy tắc này quan trọng nhất với đề này, vì scheduler hỏng thì cả hệ thống không khởi động.
Mọi người dùng cùng một bản xv6 gốc (ghi ở mục “Phiên bản xv6 gốc”), không tự cập nhật bản khác<<<<<<< khoi/readme-base-note
## Nguồn code gốc

Repo dùng bản xv6-riscv của MIT (https://github.com/mit-pdos/xv6-riscv) làm nền.
Tag `base-xv6` (commit `c787f03`) đánh dấu điểm xuất phát của nhóm.
Các commit trước tag này thuộc lịch sử gốc của xv6, không phải đóng góp của nhóm.

Để xem riêng phần việc của nhóm:

    git log --oneline base-xv6..main
    git shortlog -sn base-xv6..main

## Build và chạy

    make qemu

## Cấu trúc thư mục của nhóm

- `kernel/rbtree.h`, `kernel/rbtree.c`: cây đỏ-đen dùng cho hàng đợi CFS
- `docs/`: ghi chú và tài liệu
