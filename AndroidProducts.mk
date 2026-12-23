#
# Copyright (C) 2026 The Android Open Source Project
# SPDX-License-Identifier: Apache-2.0
#

PRODUCT_MAKEFILES := \
    $(LOCAL_DIR)/twrp_serenity.mk \
    $(LOCAL_DIR)/pb_serenity.mk

COMMON_LUNCH_CHOICES := \
    twrp_serenity-bp2a-eng \
    twrp_serenity-bp2a-userdebug
