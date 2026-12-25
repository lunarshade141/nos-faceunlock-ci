#!/usr/bin/env bash
set -euo pipefail

# Strict ARMv8.0 / ELF gate for SD632 Cortex-A53
# Fails on: non-AArch64 ELF or any ARMv8.1+ LSE atomic instruction outside
# compiler-rt's runtime-hwcap-dispatched __aarch64_* helpers.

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

  # Parse objdump -d tracking current symbol; check ONLY mnemonic column (exact match).
  bad="$($OBJDUMP -d "$f" 2>/dev/null | awk '
    /^[0-9a-f]+ <[^>]+>:$/ { sym=$2; gsub(/[<>:]/,"",sym); next }
    {
      # Column 3 is the instruction mnemonic in GNU objdump output
      m = $3
      if (m ~ /^(cas|casa|casal|casl|casb|cash|casab|casah|casalb|casalh|caslb|caslh|swp|swpa|swpal|swpl|swpb|swph|swpab|swpah|swpalb|swpalh|swplb|swplh|ldadd|ldadda|ldaddal|ldaddl|stadd|staddl|ldclr|ldclra|ldclral|ldclrl|stclr|stclrl|ldeor|ldeora|ldeoral|ldeorl|steor|steorl|ldset|ldseta|ldsetal|ldsetl|stset|stsetl|ldsmax|ldsmaxa|ldsmaxal|ldsmaxl|ldsmin|ldsmina|ldsminal|ldsminl|ldumax|ldumaxa|ldumaxal|ldumaxl|ldumin|ldumina|lduminal|lduminl)$/) {
        if (sym ~ /^__aarch64_(cas|swp|ldadd|ldclr|ldeor|ldset|ldsmax|ldsmin|ldumax|ldumin)/) {
          print "NOTE_HWCAP " sym ": " $0
        } else {
          print "FAIL_LSE " sym ": " $0
        }
      }
    }
  ')"
  if grep -q '^NOTE_HWCAP ' <<<"$bad"; then
    echo "  INFO: hwcap-dispatched compiler-rt outline-atomic helpers present (safe on ARMv8.0):"
    grep '^NOTE_HWCAP ' <<<"$bad" | head -n 10
  fi
  if grep -q '^FAIL_LSE ' <<<"$bad"; then
    echo "FAIL: unguarded ARMv8.1+ LSE instructions found in $f:"
    grep '^FAIL_LSE ' <<<"$bad" | head -n 20
    FAIL=1
  else
    echo "  OK: zero unguarded LSE instructions detected"
  fi
done

exit "$FAIL"
