#!/usr/bin/env bash
# run_sio1_uart.sh - red/green NVC gate for psx_patches/0036 (SIO1 as a serial port).
#
# Analyzes the CURRENT psx/rtl/sio.vhd and the bench. Like run_sio_dsr.sh it does
# not apply psx_patches/, so the RED baseline stays reproducible:
#
#   tools/apply_psx_patches.sh             # full stack incl. 0036
#   sim/nvc/run_sio1_uart.sh               # -> GREEN: tb_sio1_regs + tb_sio1_uart pass
#   sim/nvc/run_sio1_uart.sh --red         # 0036 taken back out of a scratch sio.vhd: tb_sio1_regs must FAIL
#
# tb_sio1_regs uses only the register interface, so it elaborates on the stub too;
# tb_sio1_uart needs 0036's far-end ports.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
WD="$HERE/build/sio1_uart"
command -v nvc >/dev/null 2>&1 || { echo "error: nvc not found" >&2; exit 1; }
rm -rf "$WD"; mkdir -p "$WD"
NVC="nvc --std=2008 --work=work:$WD/work"

if [ "${1:-}" = "--red" ]; then
  # the RED baseline is THIS tree's sio.vhd with 0036 taken back out (0001..0034 stay)
  cp "$ROOT/psx/rtl/sio.vhd" "$WD/sio.vhd"
  if patch -s -R --dry-run "$WD/sio.vhd" < <(sed -n '/^--- a\/rtl\/sio.vhd/,/^--- a\/rtl\/psx_top.vhd/p' "$ROOT/psx_patches/0036-s573-sio1-uart.patch" | sed '$d') >/dev/null 2>&1; then
    patch -s -R "$WD/sio.vhd" < <(sed -n '/^--- a\/rtl\/sio.vhd/,/^--- a\/rtl\/psx_top.vhd/p' "$ROOT/psx_patches/0036-s573-sio1-uart.patch" | sed '$d')
    echo "(RED: 0036 reverse-applied to a scratch copy of sio.vhd)"
  else
    echo "(RED: this sio.vhd has no 0036 in it)"
  fi
  awk '/^-- @@ far-end bench/{exit} {print}' "$HERE/tb_sio1_uart.vhd" > "$WD/tb_regs_only.vhd"
  $NVC -a --relaxed "$WD/sio.vhd" "$WD/tb_regs_only.vhd"
  $NVC -e tb_sio1_regs
  out="$($NVC -r --exit-severity=failure tb_sio1_regs 2>&1)" || true
  echo "$out"
  if echo "$out" | grep -q "RESULT: FAIL (sio1_regs)"; then
    echo "OK: RED as expected -- this sio.vhd does not transmit."; exit 0
  fi
  echo "unexpected: the register bench did not fail on this tree" >&2; exit 1
fi

$NVC -a --relaxed "$ROOT/psx/rtl/sio.vhd" "$HERE/tb_sio1_uart.vhd"
rc=0
for tb in tb_sio1_regs tb_sio1_uart; do
  $NVC -e $tb
  out="$($NVC -r --exit-severity=failure $tb 2>&1)" || true
  echo "$out"
  echo "$out" | grep -q "RESULT: PASS" || rc=1
done
[ $rc = 0 ] && echo "OK: sio1_uart GREEN" || echo "sio1_uart FAILED" >&2
exit $rc
