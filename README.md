# nos-faceunlock-ci

Public CI scaffold to build and verify a standard AOSP AIDL `IFace` HAL bridge
(`android.hardware.biometrics.face.IFace/default`, **V3/V4**, `SensorStrength::WEAK`)
for Nothing OS 5 (Android 17) on **Redmi 7 (`onclite`, SD632, ARMv8.0 Cortex-A53)**.

## Hard Rules
- **No `services.jar` edits** — registers a real `IFace/default` service.
- **No Samsung `ISehBiometricsFace`** — pure AOSP AIDL only.
- **No proprietary blobs, keys, tokens, logs, or ROM files** in this repo.
- **ARMv8.0 strict**: compiled `-march=armv8-a`; CI fails on LSE/ARMv8.1+ opcodes or missing `DT_NEEDED`.
- **Weak/convenience biometric only**: `SensorStrength::WEAK`, PIN always fallback, never payments/keystore, no network.

## Local Integration (after downloading CI artifacts)
1. Verify `sha256sum -c SHA256SUMS.txt`.
2. Run `./scripts/check_elf.sh` on any locally supplied Megvii arm64 `.so` libs.
3. Sign any APK locally with your own keystore (never committed).
4. Place files under `/system/system_ext/` (keep `/vendor` untouched).
