---
name: Hardware Bringup Report (Zero-UART)
about: Report a TORAIZ SP-16 RAM-boot bringup attempt using fb0 postcodes, imx2-wdt, and eth0 SSH capture
title: "[bringup] Stage X: "
labels: bringup, hardware
---

## Bringup Metadata

- **HIL Stage:** `stage-0` / `stage-1` / `stage-2` / `stage-3` / `stage-4` / `stage-5` / `stage-6`
- **newkernel VERSION / commit:**
- **bootmenu version:**
- **USB Stick:** FAT32, removable (`run_from=stick`)

## Zero-UART Telemetry Capture

- **Last `fb0` Postcode (`boot-postcode`):** (photo/hex code observed on 480x272 LCD)
- **`imx2-wdt` Watchdog Behavior:** (did unit reboot cleanly after timeout? Y/N, approx seconds)
- **`eth0` (`LAN8720A-CP`) Link & SSH Capture:** (reachable at `${SP16_IP}`? `dmesg` / `pstore` / netconsole excerpt)

## Safety Verification

- [ ] Unit boots back into stock firmware after removing USB stick and power-cycling (Zero-Flash confirmed)
- [ ] No private RFC 1918 IPs, MAC addresses, or host paths included in logs (`INV-FW-03`)

## Observed Behavior & Notes
