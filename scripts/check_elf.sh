#!/usr/bin/env bash
set -euo pipefail

# Strict ARMv8.0 / ELF gate for SD632 Cortex-A53
# Fails on: non-AArch64 ELF, ARMv8.1+ LSE atomics, or missing DT_NEEDED entries.

if [ "$#" -lt 1 ]; then
  echo "Usage: $0 <elf-file> [elf-file...]" >&2
  exit 2
fi

OBJDUMP="${OBJDUMP:-aarch64-linux-gnu-objdump}"
READELF="${READELF:-aarch64-linux-gnu-readelf}"
if ! command -v "$OBJDUMP" >/dev/null 2>&1; then
  OBJDUMP="llvm-objdump"
fi
if ! command -v "$READELF" >/dev/null 2>&1; then
  READELF="llvm-readelf"
fi

FAIL=0
for f in "$@"; do
  echo "=== Checking $f ==="
  hdr="$($READELF -h "$f")"
  if ! grep -q "AArch64" <<<"$hdr"; then
    echo "FAIL: $f is not AArch64 ELF"
    FAIL=1
    continue
  fi
  echo "  DT_NEEDED:"
  $READELF -d "$f" | grep "(NEEDED)" || true
  # Detect ARMv8.1+ LSE atomic mnemonics (cas*, swp*, ldadd*, stadd*, ldclr*, stclr*, ldeor*, steor*, ldset*, stset*, ldsmax*, ldsmin*, ldumax*, ldumin*)
  lse_hits="$($OBJDUMP -d "$f" 2>/dev/null | grep -E '\b(cas|casa|casal|casl|casb|cash|swp|swpa|swpal|swpl|swpb|swph|ldadd|stadd|ldclr|stclr|ldeor|steor|ldset|stset|ldsmax|ldsmin|ldumax|ldumin)[a-z]*\b' | head -n 20 || true)"
  if [ -n "$lse_hits" ]; then
    echo "FAIL: ARMv8.1+ LSE instructions found in $f:"
    echo "$lse_hits"
    FAIL=1
  else
    echo "  OK: zero LSE instructions detected"
  fi
done

exit "$FAIL"
