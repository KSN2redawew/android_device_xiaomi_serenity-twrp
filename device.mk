#
# Copyright (C) 2026 The Android Open Source Project
# SPDX-License-Identifier: Apache-2.0
#

LOCAL_PATH := device/xiaomi/serenity

AB_OTA_POSTINSTALL_CONFIG += \
    RUN_POSTINSTALL_system=true \
    POSTINSTALL_PATH_system=system/bin/otapreopt_script \
    FILESYSTEM_TYPE_system=erofs \
    POSTINSTALL_OPTIONAL_system=true

# Boot control HAL (A17 uses AIDL V1)
PRODUCT_PACKAGES += \
    android.hardware.boot-service.default_recovery

# Health HAL (A17 uses AIDL V5)
PRODUCT_PACKAGES += \
    android.hardware.health-service.example_recovery

# Runtime deps for prebuilt AIDL Gatekeeper
PRODUCT_PACKAGES += \
    libgatekeeper

ENABLE_VIRTUAL_AB := true
$(call inherit-product, $(SRC_TARGET_DIR)/product/virtual_ab_ota/launch_with_vendor_ramdisk.mk)

PRODUCT_PACKAGES_DEBUG += \
    update_engine_client

PRODUCT_PACKAGES += \
    otapreopt_script \
    cppreopts.sh \
    update_engine \
    update_verifier \
    update_engine_sideload

# Dynamic partitions
PRODUCT_USE_DYNAMIC_PARTITIONS := true

# EROFS tools
PRODUCT_PACKAGES += \
    mkfs.erofs.recovery \
    dump.erofs.recovery \
    fsck.erofs.recovery

# API level (from A17 ro.product.first_api_level=35)
PRODUCT_SHIPPING_API_LEVEL := 35

# Fastbootd
PRODUCT_PACKAGES += \
    android.hardware.fastboot-service.example_recovery \
    fastbootd

# Helpers invoked by init.recovery.common.rc and init.recovery.usb.rc
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/recovery/root/system/bin/create_splloader_dual_slot_byname_path.sh:recovery/root/system/bin/create_splloader_dual_slot_byname_path.sh \
    $(LOCAL_PATH)/recovery/root/system/bin/usb_udc_watch.sh:recovery/root/system/bin/usb_udc_watch.sh \
    $(LOCAL_PATH)/recovery/root/system/bin/dump_logs.sh:recovery/root/system/bin/dump_logs.sh

# Prebuilt A17 crypto HALs, Unisoc AIDL bootctl, vendor libraries, firmware, and VINTF manifests
PRODUCT_COPY_FILES += \
    $(call find-copy-subdir-files,*,$(LOCAL_PATH)/recovery/root/vendor,recovery/root/vendor) \
    $(call find-copy-subdir-files,*,$(LOCAL_PATH)/recovery/root/system/etc/vintf,recovery/root/system/etc/vintf) \
    $(call find-copy-subdir-files,*,$(LOCAL_PATH)/recovery/root/system/bin/hw,recovery/root/system/bin/hw) \
    $(call find-copy-subdir-files,*,$(LOCAL_PATH)/recovery/root/system/lib64,recovery/root/system/lib64) \
    $(call find-copy-subdir-files,*,$(LOCAL_PATH)/recovery/root/lib/modules,recovery/root/lib/modules)

# Ensure theme resources exist when moved to vendor_boot
PRODUCT_COPY_FILES += \
    $(call find-copy-subdir-files,*,bootable/recovery/gui/theme/common/fonts,recovery/root/twres/fonts) \
    $(call find-copy-subdir-files,*,bootable/recovery/gui/theme/common/languages,recovery/root/twres/languages) \
    bootable/recovery/gui/theme/common/portrait.xml:recovery/root/twres/portrait.xml \
    $(call find-copy-subdir-files,*,bootable/recovery/gui/theme/portrait_hdpi,recovery/root/twres)
