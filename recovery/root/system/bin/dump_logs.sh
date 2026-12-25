#!/system/bin/sh
# Temporary diagnostic log dumper for serenity A17 TWRP bringup.
# Safely dumps /tmp/recovery.log, dmesg, logcat, DRM/USB state to MicroSD,
# USB-OTG, /rescue, /cache, and /blackbox without touching metadata/prodnv/userdata.

TAG="SERENITY-A17-DEBUG-20261225-V4"
STAGE="/tmp/twrp_dump_stage"
MNT_BASE="/tmp/twrp_log_mnt"

klog() {
    echo "<6>twrp_dump_logs: $1" > /dev/kmsg 2>/dev/null
}

collect_snapshot() {
    PASS="$1"
    mkdir -p "$STAGE" 2>/dev/null

    {
        echo "=== $TAG PASS=$PASS ==="
        echo "date=$(date 2>/dev/null)"
        echo "uptime=$(cat /proc/uptime 2>/dev/null)"
        echo "id=$(id 2>/dev/null)"
        echo "getenforce=$(getenforce 2>/dev/null)"
        echo "ro.hardware=$(getprop ro.hardware)"
        echo "ro.boot.hardware=$(getprop ro.boot.hardware)"
        echo "ro.boot.slot_suffix=$(getprop ro.boot.slot_suffix)"
        echo "ro.bootmode=$(getprop ro.bootmode)"
        echo "kernel=$(cat /proc/version 2>/dev/null)"
        echo "cmdline=$(cat /proc/cmdline 2>/dev/null)"
        echo "--- /proc/bootconfig ---"
        cat /proc/bootconfig 2>/dev/null
        echo "--- key files ---"
        ls -la /system/bin/recovery /system/bin/adbd /system/lib64/libminuitwrp.so /init.recovery.* 2>&1
        echo "--- getprop ---"
        getprop 2>&1
    } > "$STAGE/info.txt"

    dmesg > "$STAGE/dmesg.txt" 2>&1

    if [ -x /system/bin/logcat ]; then
        /system/bin/logcat -b all -d -t 5000 > "$STAGE/logcat.txt" 2>&1
    fi

    if [ -f /tmp/recovery.log ]; then
        cp -f /tmp/recovery.log "$STAGE/recovery.log" 2>/dev/null
    else
        echo "NO /tmp/recovery.log YET (PASS=$PASS)" > "$STAGE/recovery.log"
    fi

    if [ -f /tmp/usb_udc_watch.log ]; then
        cp -f /tmp/usb_udc_watch.log "$STAGE/usb_udc_watch.log" 2>/dev/null
    fi

    {
        echo "=== HW STATE PASS=$PASS ==="
        echo "--- ps -A ---"
        ps -A 2>&1
        echo "--- /proc/mounts ---"
        cat /proc/mounts 2>&1
        echo "--- /proc/modules ---"
        cat /proc/modules 2>&1
        echo "--- /dev/dri /dev/graphics /dev/input ---"
        ls -la /dev/dri /dev/graphics /dev/input 2>&1
        echo "--- /dev/usb-ffs /sys/class/udc ---"
        ls -la /dev/usb-ffs /dev/usb-ffs/adb /dev/usb-ffs/mtp /dev/usb-ffs/fastboot /sys/class/udc 2>&1
        echo "--- /config/usb_gadget/g1 ---"
        ls -la /config/usb_gadget/g1 /config/usb_gadget/g1/configs/b.1 /config/usb_gadget/g1/functions 2>&1
        for f in /config/usb_gadget/g1/UDC /config/usb_gadget/g1/idVendor /config/usb_gadget/g1/idProduct /config/usb_gadget/g1/bDeviceClass /config/usb_gadget/g1/strings/0x409/* /config/usb_gadget/g1/configs/b.1/strings/0x409/*; do
            [ -f "$f" ] && echo "$f=$(cat "$f" 2>&1)"
        done
        echo "--- /sys/class/drm ---"
        ls -la /sys/class/drm 2>&1
        for f in /sys/class/drm/*/status /sys/class/drm/*/enabled /sys/class/drm/*/modes; do
            [ -f "$f" ] && echo "[$f]" && head -n 10 "$f" 2>&1
        done
        echo "--- /sys/class/backlight ---"
        ls -la /sys/class/backlight 2>&1
        for f in /sys/class/backlight/*/*; do
            [ -f "$f" ] && echo "$f=$(head -n 1 "$f" 2>&1)"
        done
        echo "--- /dev/block ---"
        ls -la /dev/block/by-name /dev/block/mmcblk* /dev/block/sd* 2>&1
        echo "--- /sys/fs/pstore ---"
        ls -la /sys/fs/pstore 2>&1
    } > "$STAGE/hw_state.txt"

    if [ -d /sys/fs/pstore ]; then
        for pf in /sys/fs/pstore/*; do
            if [ -f "$pf" ]; then
                cp -f "$pf" "$STAGE/pstore_$(basename "$pf").txt" 2>/dev/null
            fi
        done
    fi

    # Optional DRM state via debugfs if allowed
    mkdir -p "$MNT_BASE/dbg" 2>/dev/null
    if mount -t debugfs none "$MNT_BASE/dbg" 2>/dev/null; then
        for sf in "$MNT_BASE"/dbg/dri/*/state "$MNT_BASE"/dbg/dri/*/framebuffer; do
            [ -f "$sf" ] && {
                echo "=== $sf ==="
                cat "$sf" 2>&1
            } >> "$STAGE/dri_debugfs.txt"
        done
        umount "$MNT_BASE/dbg" 2>/dev/null
    fi
}

try_dump_to() {
    DEV="$1"
    LABEL="$2"
    TYPES="$3"
    PASS="$4"

    [ -e "$DEV" ] || return 1

    # Resolve symlinks so we can detect if already mounted
    REAL_DEV=$(readlink -f "$DEV" 2>/dev/null)
    [ -z "$REAL_DEV" ] && REAL_DEV="$DEV"
    EXISTING_MP=$(awk -v d="$REAL_DEV" -v d2="$DEV" '$1==d || $1==d2 {print $2; exit}' /proc/mounts 2>/dev/null)

    UNMOUNT_AFTER=0
    if [ -n "$EXISTING_MP" ]; then
        MP="$EXISTING_MP"
        MOUNTED=1
    else
        MP="$MNT_BASE/$LABEL"
        mkdir -p "$MP" 2>/dev/null
        MOUNTED=0
        for FS in $TYPES; do
            if [ "$FS" = "auto" ]; then
                mount -o rw "$DEV" "$MP" 2>/dev/null && MOUNTED=1 && UNMOUNT_AFTER=1 && break
            else
                mount -t "$FS" -o rw "$DEV" "$MP" 2>/dev/null && MOUNTED=1 && UNMOUNT_AFTER=1 && break
            fi
        done
    fi

    if [ "$MOUNTED" -ne 1 ]; then
        return 1
    fi

    DST="$MP/twrp_logs"
    mkdir -p "$DST" 2>/dev/null
    for sf in "$STAGE"/*; do
        [ -f "$sf" ] && cp -f "$sf" "$DST/" 2>/dev/null
    done
    # Also drop a copy of latest logs with pass number for info/dmesg/recovery
    cp -f "$STAGE/dmesg.txt" "$DST/dmesg_p${PASS}.txt" 2>/dev/null
    cp -f "$STAGE/recovery.log" "$DST/recovery_p${PASS}.log" 2>/dev/null
    echo "$TAG pass=$PASS dev=$DEV mp=$MP date=$(date 2>/dev/null)" > "$DST/BUILD_TAG.txt" 2>/dev/null
    sync
    [ "$UNMOUNT_AFTER" -eq 1 ] && umount "$MP" 2>/dev/null
    klog "dumped pass=$PASS to $LABEL ($DEV @ $MP)"
    return 0
}

klog "started $TAG"

# Capture snapshots at ~5s, 12s, 22s, 35s, 55s after boot
for WAIT in 5 7 10 13 20; do
    sleep "$WAIT"
    PASS="${PASS:-0}"
    PASS=$((PASS + 1))

    collect_snapshot "$PASS"

    # 1. MicroSD card (easiest to pull on non-rooted devices)
    try_dump_to "/dev/block/mmcblk1p1" "sd" "vfat exfat ext4 auto" "$PASS" || \
        try_dump_to "/dev/block/mmcblk1" "sd" "vfat exfat ext4 auto" "$PASS"

    # 2. USB-OTG
    try_dump_to "/dev/block/sda1" "otg" "vfat exfat ext4 auto" "$PASS" || \
        try_dump_to "/dev/block/sda" "otg" "vfat exfat ext4 auto" "$PASS"

    # 3. Unencrypted stock /mnt/rescue (ext4)
    try_dump_to "/dev/block/by-name/rescue" "rescue" "ext4 f2fs" "$PASS"

    # 4. /cache if present
    try_dump_to "/dev/block/by-name/cache" "cache" "ext4 f2fs" "$PASS"

    # 5. /blackbox if present
    try_dump_to "/dev/block/by-name/blackbox" "blackbox" "ext4 f2fs" "$PASS"
done

klog "finished all passes ($TAG)"
