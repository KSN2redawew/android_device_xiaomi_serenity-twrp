#!/system/bin/sh
# Ensure ConfigFS USB gadget binds to the real UDC once musb probes and adbd is ready.

log_kmsg() {
    echo "<6>usb_udc_watch: $1" > /dev/kmsg 2>/dev/null
}

# Wait up to 15s for any UDC controller to appear in /sys/class/udc
UDC=""
for _i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30; do
    for d in /sys/class/udc/*; do
        if [ -e "$d" ]; then
            UDC=$(basename "$d")
            break
        fi
    done
    [ -n "$UDC" ] && break
    sleep 0.5
done

if [ -z "$UDC" ]; then
    log_kmsg "no UDC found under /sys/class/udc"
    exit 0
fi

log_kmsg "detected UDC=$UDC"
setprop sys.usb.controller "$UDC"

# Wait up to 15s for adbd to finish writing FunctionFS descriptors
for _i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30; do
    READY=$(getprop sys.usb.ffs.ready)
    [ "$READY" = "1" ] && break
    sleep 0.5
done

CUR=$(cat /config/usb_gadget/g1/UDC 2>/dev/null)
if [ -z "$CUR" ] || [ "$CUR" = "none" ]; then
    echo "0x18d1" > /config/usb_gadget/g1/idVendor 2>/dev/null
    echo "0xd001" > /config/usb_gadget/g1/idProduct 2>/dev/null
    echo "adb" > /config/usb_gadget/g1/configs/b.1/strings/0x409/configuration 2>/dev/null
    rm -f /config/usb_gadget/g1/configs/b.1/f1 /config/usb_gadget/g1/configs/b.1/f2 2>/dev/null
    ln -s /config/usb_gadget/g1/functions/ffs.adb /config/usb_gadget/g1/configs/b.1/f1 2>/dev/null
    echo "$UDC" > /config/usb_gadget/g1/UDC 2>/dev/null
    setprop sys.usb.state adb
    log_kmsg "bound g1/UDC=$UDC (ffs.ready=$(getprop sys.usb.ffs.ready))"
else
    log_kmsg "g1/UDC already bound to $CUR"
fi
