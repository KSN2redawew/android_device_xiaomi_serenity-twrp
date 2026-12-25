#!/system/bin/sh
# Ensure ConfigFS USB gadget binds to the real UDC once musb probes and adbd is ready.

LOG=/tmp/usb_udc_watch.log
log_msg() {
    echo "$(date 2>/dev/null) usb_udc_watch: $1" >> "$LOG" 2>/dev/null
    echo "<6>usb_udc_watch: $1" > /dev/kmsg 2>/dev/null
}

log_msg "started (configfs=$(getprop sys.usb.configfs) config=$(getprop sys.usb.config) ctrl=$(getprop sys.usb.controller))"

# Wait up to 20s for any UDC controller to appear in /sys/class/udc
UDC=""
for _i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do
    for d in /sys/class/udc/*; do
        if [ -e "$d" ]; then
            UDC=$(basename "$d")
            break
        fi
    done
    [ -n "$UDC" ] && break
    sleep 1
done

if [ -z "$UDC" ]; then
    log_msg "ERROR: no UDC found under /sys/class/udc"
    exit 0
fi

log_msg "detected UDC=$UDC"
setprop sys.usb.controller "$UDC"

# Wait up to 20s for adbd to finish writing FunctionFS descriptors
for _i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do
    READY=$(getprop sys.usb.ffs.ready)
    [ "$READY" = "1" ] && break
    sleep 1
done

log_msg "after wait: ffs.ready=$(getprop sys.usb.ffs.ready) state=$(getprop sys.usb.state) adbd=$(getprop init.svc.adbd)"

CUR=$(cat /config/usb_gadget/g1/UDC 2>/dev/null)
if [ -z "$CUR" ] || [ "$CUR" = "none" ]; then
    echo "0x18d1" > /config/usb_gadget/g1/idVendor 2>>"$LOG"
    echo "0xd001" > /config/usb_gadget/g1/idProduct 2>>"$LOG"
    echo "adb" > /config/usb_gadget/g1/configs/b.1/strings/0x409/configuration 2>>"$LOG"
    rm -f /config/usb_gadget/g1/configs/b.1/f1 /config/usb_gadget/g1/configs/b.1/f2 2>>"$LOG"
    ln -s /config/usb_gadget/g1/functions/ffs.adb /config/usb_gadget/g1/configs/b.1/f1 2>>"$LOG"
    echo "$UDC" > /config/usb_gadget/g1/UDC 2>>"$LOG"
    RC=$?
    setprop sys.usb.state adb
    log_msg "bound g1/UDC=$UDC rc=$RC now=$(cat /config/usb_gadget/g1/UDC 2>/dev/null)"
else
    log_msg "g1/UDC already bound to $CUR"
fi
