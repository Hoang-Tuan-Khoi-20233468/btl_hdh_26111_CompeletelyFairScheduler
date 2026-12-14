#!/bin/bash
set -u

if [ $# -lt 4 ]; then
    echo "Usage: $0 <CPUS> <CMD> <TIMEOUT_SEC> <EXPECTED>" >&2
    exit 1
fi

CPUS="$1"
CMD="$2"
TIMEOUT_SEC="$3"
EXPECTED="$4"
QEMU_OVERRIDE="${QEMU:-}"

if ! command -v expect >/dev/null 2>&1; then
    echo ">>> ERROR: 'expect' is not installed!" >&2
    exit 1
fi

echo "=================================================="
echo "Running test: make CPUS=$CPUS qemu"
echo "Command: $CMD"
echo "Timeout: $TIMEOUT_SEC seconds"
echo "Expected Output: $EXPECTED"
echo "=================================================="

# Ensure clean fs.img before each QEMU run if mkfs is already built
if [ -x mkfs/mkfs ]; then
    rm -f fs.img
    if ! make fs.img >/dev/null; then
        echo ">>> ERROR: Failed to build clean fs.img!" >&2
        exit 1
    fi
fi

# Run QEMU via expect; fail on any boot error, premature EOF, panic, or timeout
expect -f - -- "$CPUS" "$CMD" "$TIMEOUT_SEC" "$EXPECTED" "$QEMU_OVERRIDE" <<'EXPECT_EOF'
set cpus          [lindex $argv 0]
set cmd           [lindex $argv 1]
set timeout_sec   [lindex $argv 2]
set expected      [lindex $argv 3]
set qemu_override [lindex $argv 4]

log_user 1

proc cleanup {} {
    catch { send "\001x" }
    set timeout 5
    catch { expect eof }
    catch { close }
    catch { wait }
}

set timeout 60
if {$qemu_override ne ""} {
    set spawn_err [catch {spawn make "CPUS=$cpus" "QEMU=$qemu_override" qemu} err]
} else {
    set spawn_err [catch {spawn make "CPUS=$cpus" qemu} err]
}
if {$spawn_err} {
    puts "\n>>> ERROR: Failed to spawn make/QEMU: $err"
    exit 1
}

# 1. Wait for xv6 to boot and start init/sh
expect {
    "init: starting sh" {
        # booted, now wait for shell prompt
    }
    "panic" {
        puts "\n>>> ERROR: Kernel panic during boot!"
        cleanup
        exit 1
    }
    eof {
        puts "\n>>> ERROR: QEMU/make exited unexpectedly before xv6 booted!"
        catch { wait }
        exit 1
    }
    timeout {
        puts "\n>>> ERROR: Timed out waiting for xv6 to boot!"
        cleanup
        exit 1
    }
}

# 2. Wait for shell prompt "$ " and send command
expect {
    "$ " {
        send "$cmd\r"
    }
    "panic" {
        puts "\n>>> ERROR: Kernel panic waiting for shell prompt!"
        cleanup
        exit 1
    }
    eof {
        puts "\n>>> ERROR: QEMU exited unexpectedly before shell prompt!"
        catch { wait }
        exit 1
    }
    timeout {
        puts "\n>>> ERROR: Timed out waiting for shell prompt!"
        cleanup
        exit 1
    }
}

# 3. Wait for test completion
set timeout $timeout_sec
if {$expected ne ""} {
    expect {
        -exact $expected {
            cleanup
            exit 0
        }
        "PROJECT TESTS FAILED" {
            puts "\n>>> ERROR: Project tests failed!"
            cleanup
            exit 1
        }
        "FAILED" {
            puts "\n>>> ERROR: Test reported FAILED!"
            cleanup
            exit 1
        }
        "panic" {
            puts "\n>>> ERROR: Kernel panic during '$cmd'!"
            cleanup
            exit 1
        }
        eof {
            puts "\n>>> ERROR: QEMU exited unexpectedly before seeing: $expected"
            catch { wait }
            exit 1
        }
        timeout {
            puts "\n>>> ERROR: Timed out waiting for: $expected"
            cleanup
            exit 1
        }
    }
} else {
    # Long-running stress test (e.g., grind): pass only if it survives
    # the full timeout without panic or premature QEMU exit.
    expect {
        "panic" {
            puts "\n>>> ERROR: Kernel panic during '$cmd'!"
            cleanup
            exit 1
        }
        eof {
            puts "\n>>> ERROR: QEMU exited unexpectedly during '$cmd'!"
            catch { wait }
            exit 1
        }
        timeout {
            cleanup
            exit 0
        }
    }
}
EXPECT_EOF
RESULT=$?

if [ $RESULT -eq 0 ]; then
    echo ">>> TEST PASSED!"
    exit 0
else
    echo ">>> TEST FAILED (exit code: $RESULT)!"
    exit 1
fi
