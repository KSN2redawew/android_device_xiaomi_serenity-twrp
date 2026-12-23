# TWRP Device Tree for Redmi A5 (serenity) — Android 17 Vendor

Ported from `KSN2redawew/android_device_xiaomi_serenity-twrp` (A15/vendor A13) to Android 17 vendor (`F:\fowa\Serenity-a17`), targeting the **TWRP A16** build branch (`twrp_serenity-eng`).

## What changed vs the old A15 tree

### 1. Decryption (why the old A14/A15 patches broke)
- The old tree was hacked around **PBRP Android 12.1** using HIDL `gatekeeper@1.0`, C++ `keymint@2.0`, `hwservicemanager`, `libcxx_verbose_abort.patch`, `vold_android15_keyblob.patch` (which blindly forced `createOperation(..., true)`), and `vold_recovery_fscrypt_keyring.patch`.
- **Android 17 vendor** ships:
  - **Rust KeyMint AIDL V5**: `/vendor/bin/hw/android.hardware.security.keymint-unisoc.service.trusty` (statically linked — only needs `libbinder_ndk.so`, `liblog.so`, `libc.so`!).
  - **AIDL Gatekeeper V1**: `/vendor/bin/hw/android.hardware.gatekeeper-service.trusty` (+ 10 transitive vendor libs in `recovery/root/vendor/lib64`).
  - Both Trusty TA blobs: `keymint.elf` and `gatekeeper.elf` in `recovery/root/vendor/firmware/`.
- `init.recovery.serenity.rc` now triggers on `servicemanager.ready=true` (not `hwservicemanager`), passes `--dev /dev/trusty-ipc-dev0`, declares AIDL interfaces, and sets stock A17 props via `resetprop` before KeyMint starts.
- **No `vold` or `libcxx` patches are needed on TWRP A16.** Do NOT apply the old `libcxx_verbose_abort.patch`, `vold_android15_keyblob.patch`, or `vold_recovery_fscrypt_keyring.patch` on TWRP A16.

> **Security patch mismatch note:** In `F:\fowa\Serenity-a17`, `vendor_boot/ramdisk/prop.default` is from `A17.0.5.0.XGWMIXM` (`2026-11-01`), while `system_a/system/build.prop` is from `A17.0.4.0.XGWMIXM` (`2026-10-01`). Vendor patch is `2026-11-05` in both. Default is set to `2026-11-01`. If decrypting `A17.0.4.0` userdata fails with key patch mismatch, change `2026-11-01` -> `2026-10-01` in `BoardConfig.mk` and `recovery/root/init.recovery.serenity.rc`.

### 2. Kernel, DTB, Modules, Partitions
- `prebuilt/dtb.img`: updated from `vendor_boot/dtb` (146,658 bytes).
- `BOARD_KERNEL_CMDLINE`: added `erofs.reserved_pages=64` from A17 `vendor_boot/header`.
- `recovery/root/lib/modules/`: all 152+ modules from A17 `vendor_boot/ramdisk/lib/modules/`, plus `hq_tp.ko`, `sprd_touchscreen_ts.ko`, `focaltech_ft8057_spi_ts.ko`, `novatek_nt36528a_spi_ts.ko`, `omnivision_tcm_td4160_ts.ko` from `vendor_dlkm_a/lib/modules/` (appended to `modules.load.recovery` and `modules.dep`).
- `recovery/root/vendor/firmware/`: touchscreen firmware copied from `odm_a/firmware/` + `keymint.elf` and `gatekeeper.elf` from `vendor_a/firmware/`.
- Partitions: added `uni_custom` and `system_dlkm` to dynamic partition list, `AB_OTA_PARTITIONS`, `recovery.fstab`, `first_stage_ramdisk/fstab.serenity`, and `twrp.flags`.
- fstab updated with A17 f2fs `compress_extension` / `fscompress` flags.
- 64-bit only (`core_64_bit_only.mk`), matching A17 vendor (`abilist=arm64-v8a`).
- Boot/Health HALs updated to AIDL recovery services (`android.hardware.boot-service.default_recovery`, `vendor.sprd.hardware.boot-service.default_recovery`, `android.hardware.health-service.example_recovery`).

### 3. Build
```bash
source build/envsetup.sh
lunch twrp_serenity-eng
m vendorbootimage
```
Output: `out/target/product/serenity/vendor_boot.img`

If the display has DRM/minui issues on TWRP A16, `patch/graphics_drm.cpp` is kept as a reference from the old tree.

### 4. On-device decryption verification
```bash
adb shell getprop ro.hardware
adb shell ps -A | grep -E "keymint|gatekeeper|keystore2|servicemanager"
adb shell service check android.hardware.security.keymint.IKeyMintDevice/default
adb shell service check android.hardware.gatekeeper.IGatekeeper/default
adb shell logcat -b all -d | grep -iE "keymint|gatekeeper|vold|fscrypt|keystore"
```
