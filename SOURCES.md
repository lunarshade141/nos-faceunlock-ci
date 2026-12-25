# Upstream Public Sources & Licences

| Component | Repository | Licence | Notes |
|---|---|---|---|
| ParanoidSense (`co.aospa.sense`) | https://github.com/AOSPA/android_packages_apps_ParanoidSense | Apache 2.0 | Reference face unlock app & `ISenseService` interface |
| Vendor Face Configs | https://github.com/AOSPA/android_vendor_pa-biometrics-face | Apache 2.0 | Reference privapp/default permissions XMLs |
| AIDL `IFace` Interface | https://android.googlesource.com/platform/hardware/interfaces (`biometrics/face/aidl`) | Apache 2.0 | Pure AOSP V3/V4 AIDL definitions (no Samsung `ISehBiometricsFace`) |
| Common Biometrics AIDL | https://android.googlesource.com/platform/hardware/interfaces (`biometrics/common/aidl`) | Apache 2.0 | `SensorStrength::WEAK`, `CommonProps`, etc. |

## Proprietary Engine (NOT stored in this repository)
- Megvii arm64 libraries (`libmegface.so`, `libMegviiUnlock.so`, `libFaceDetectCA.so`, etc.) are closed-source binaries.
- They are downloaded **locally** by the ROM maintainer, verified for ARMv8.0 safety (no LSE), and NEVER committed to this repo or uploaded to CI.

Exact commit SHAs and artifact SHA-256 digests are generated automatically in CI (`SHA256SUMS.txt`).
