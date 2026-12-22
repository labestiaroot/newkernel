# Network

Labels are explained in the [README](./README.md). Use `${SP16_IP}` for the unit's address.

| Fact | How we know | Date |
| :--- | :--- | :--- |
| The 6.12 init ([#26](https://github.com/labestiaroot/newkernel/pull/26)) does **DHCP first**: `udhcpc -i eth0 -n -t 3 -T 2` with an event script that really applies the lease, else the `sp16_ip=` address from the command line, else `169.254.16.16/16`. It logs `SP16_NET_UP: eth0 <addr>` with the address read back from `ip`. | #26 code + measured | 2026-12-17 |
| Since the async-network change the 6.12 init runs DHCP in the **background**: the app no longer waits for it (on a unit, `SP16_K612_NET` came at 5.02 s, 3.3 s after the mount, and the app started after it). A valid `sp16_ip=` is put on eth0 first and a lease replaces it. Apps should still expect the address to appear or change after they start. | code + one unit log | 2026-12-20 |
| BusyBox `udhcpc` sets no address by itself: the event script must run `ip addr add` (and the route). A script that only prints the lease leaves eth0 without an address, and because `udhcpc` "succeeded" the static fallback is skipped. `udhcpc` without `-n` and without a script blocks for ever when there is no DHCP server. | BusyBox behaviour + measured | 2026-12-17/18 |
| **Stock's DHCP script sets only the address and netmask, no default route.** On stock, sends to `255.255.255.255` and to multicast failed silently (`ENETUNREACH`). Use the subnet broadcast address and set `IP_MULTICAST_IF` to eth0. | measured | 2026-12-12 |
| On stock, eth0 gets a fixed address about 10 s after power-on, before any app runs; who sets it was not established. Apps that want DHCP bring it up themselves, so while the boot menu waits there may be no usable network. | observed | 2026-12-06 / 2026-12-18 |
| **The SSH host key changes on every 6.12 boot.** The 6.12 init starts dropbear with `-R` (a RAM-only host key made at boot) and keys-only login (`-s -g`, no forwarding). The key also differs from whatever stock's SSH uses. Use a separate `known_hosts` file per kernel (or per boot) for the unit, rather than turning host key checking off for everything. | #26 code + measured | 2026-12-17/18 |
| Stock's SSH server (when an app starts one) is dropbear 0.52: a client needs `+ssh-rsa` and `+diffie-hellman-group1-sha1` enabled, and `/root` must be mode 755 for key login. There is no `sftp-server`, so `scp` fails; copy with `ssh unit 'cat > /path' < file`. | measured | 2026-12-06 |
| The 6.12 init's HTTP status page is on port 8080 (`/run/sp16-status.json`), and it only listens when `sp16_dev=` asks for it. Telnet only with an explicit `telnet` entry. | #26 code | 2026-12-17 |
| After an unplanned reset from 6.12, stock's network once answered only minutes later (Ethernet link flap). Wait before deciding the unit is stuck. | measured (once) | 2026-12-18 |
