#!/bin/sh
# initramfs/sp16-udhcpc.sh -- BusyBox udhcpc event script for eth0 on 6.12
# (boot contract 0.2, 6.4 step 3). udhcpc exports interface, ip, mask (prefix
# length), router, dns. Writes nothing but the interface setup and
# /etc/resolv.conf (RAM).
# shellcheck disable=SC2154 # interface, ip: set by udhcpc
IP_CMD=${SP16_IP_CMD:-ip}
case "$1" in
    deconfig)
        # udhcpc runs deconfig when it starts: the init's early address
        # (sp16_ip= put on eth0 before the app, SP16_EARLY_CIDR) stays until a
        # lease replaces it (bound flushes); any other address is flushed
        if [ -n "${SP16_EARLY_CIDR:-}" ] &&
            "$IP_CMD" -4 addr show dev "$interface" 2>/dev/null | grep -q "inet ${SP16_EARLY_CIDR} "; then
            echo "udhcpc: deconfig: early address kept until a lease"
        else
            "$IP_CMD" addr flush dev "$interface" 2>/dev/null
        fi
        "$IP_CMD" link set "$interface" up 2>/dev/null
        ;;
    bound|renew)
        "$IP_CMD" addr flush dev "$interface" 2>/dev/null
        "$IP_CMD" addr add "$ip/${mask:-24}" dev "$interface" || exit 1
        if [ -n "${router:-}" ]; then
            "$IP_CMD" route del default dev "$interface" 2>/dev/null
            for r in $router; do
                "$IP_CMD" route add default via "$r" dev "$interface" 2>/dev/null && break
            done
        fi
        if [ -n "${dns:-}" ]; then
            : > /etc/resolv.conf
            for d in $dns; do echo "nameserver $d" >> /etc/resolv.conf; done
        fi
        echo "udhcpc: $1 $ip/${mask:-24}"
        ;;
esac
exit 0
