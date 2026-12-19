#!/bin/sh
# initramfs/sp16-status.cgi -- read-only HTTP status monitor on 6.12 test
# devices (boot contract 0.2, 7.1), served by BusyBox httpd from /run/www.
# Refreshes /run/sp16-status.json and shows it with /run/sp16-app-status.json
# (written by the app, if it does). Takes no input and changes nothing else.
. /etc/sp16-bootlib.sh 2>/dev/null
phase=running; app=""; pid=""
if [ -r /run/sp16-status.json ]; then
    phase=$(sed -n 's/.*"phase":"\([^"]*\)".*/\1/p' /run/sp16-status.json)
    app=$(sed -n 's/.*"app":"\([a-z0-9_-]*\)".*/\1/p' /run/sp16-status.json)
    pid=$(sed -n 's/.*"app_pid":\([0-9]*\).*/\1/p' /run/sp16-status.json)
fi
command -v sp16_write_status >/dev/null 2>&1 && sp16_write_status /run/sp16-status.json "$phase" "$app" "$pid"
printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
printf '{"system":'
if [ -s /run/sp16-status.json ]; then cat /run/sp16-status.json; else printf 'null'; fi
printf ',"app":'
if [ -s /run/sp16-app-status.json ] && [ "$(wc -c < /run/sp16-app-status.json)" -le 65536 ]; then
    cat /run/sp16-app-status.json
else
    printf 'null'
fi
printf '}\n'
