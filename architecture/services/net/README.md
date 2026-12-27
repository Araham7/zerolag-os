# services/net/: zl-netd (network manager)

zl-netd ZeroLag ka chhota network manager hai: interfaces ko up karna, DHCP se IP lena, gateway aur DNS lagana, aur cable/WiFi jaane-aane pe sab theek rakhna. Kernel se seedha rtnetlink (bina libnl), apna DHCPv4 client, ek hi thread. Ye housekeeping CPUs pe chalta hai, RT CPUs pe kabhi nahi: network ka IRQ bhi housekeeping pe (`irqaffinity`), taaki network ka kaam audio/touch ko na chhue.

**Abhi kya bana hai (2026-12-27):** wired, virtio aur USB ethernet (naya interface aaye to khud sambhal leta hai), aur WiFi: kernel ke nl80211 se seedha (bina libnl), scan, khule (bina password) network se judna, chhoote to khud phir judna. Password wale (WPA2) network aur Bluetooth aage, isi daemon mein. Phone ka WiFi chip: SDM845 pe WCN3990, mainline ath10k driver, firmware chahiye.

```mermaid
stateDiagram-v2
    [*] --> no_carrier
    no_carrier --> discover: carrier aaya
    discover --> request: OFFER
    request --> bound: ACK (address, route, DNS)
    bound --> renew: T1 (lease ka aadha), unicast
    renew --> bound: ACK
    renew --> rebind: T2 (7/8), broadcast
    rebind --> bound: ACK
    rebind --> discover: lease khatam, address hata
    request --> discover: NAK
    renew --> discover: NAK
    bound --> no_carrier: carrier gaya, address hata
    bound --> down: zl-net down
    down --> no_carrier: zl-net up
```

## Files

| File | Kya hai |
| --- | --- |
| [`include/zl_net.h`](include/zl_net.h) | API: rtnetlink helpers, DHCP packet, control socket |
| [`src/nl.c`](src/nl.c) | rtnetlink: links ki list, up/down, address, default route, link events; tests ke liye veth aur netns |
| [`include/zl_wifi.h`](include/zl_wifi.h), [`src/nl80211.c`](src/nl80211.c) | WiFi: nl80211 (generic netlink) seedha: interfaces, scan, connect/disconnect, events; tests ke liye chhote AP helpers |
| [`src/dhcp.c`](src/dhcp.c) | DHCPv4 packet banana aur padhna (RFC 2131/2132), tooti packet pe mana |
| [`src/zl_netd.c`](src/zl_netd.c) | daemon: har interface ki state machine, poll loop, status file, `/run/zl/resolv.conf`, control socket |
| [`src/client.c`](src/client.c), [`zl-net.c`](zl-net.c) | control socket ka client aur `zl-net` CLI |
| [`tests/zl-net-test.c`](tests/zl-net-test.c) | 10 tests: alag network namespace, veth jodi, test ka apna DHCP server |
| [`tests/zl-wifi-test.c`](tests/zl-wifi-test.c) | 8 tests: nakli WiFi radios (mac80211_hwsim), doosre radio pe test ka chhota khula AP (bina hostapd) |

## Chalana

```sh
zl-netd                               # saare ethernet interfaces (lo chhod ke), baad mein aaye wale bhi
zl-netd --iface eth0                  # sirf ye
zl-netd --static usb0=192.168.7.2/24,192.168.7.1   # bina DHCP (jaise PC se USB network)
zl-net                                # halat
zl-net down eth0 | up eth0 | renew eth0           # root
zl-netd --wifi wlan0=MeraWiFi         # shuru mein is network se judo, chhoote to phir
zl-net scan wlan0; zl-net results wlan0           # aas-paas ke networks (results sab padh sakte)
zl-net connect wlan0 MeraWiFi | zl-net disconnect wlan0   # root
```

## WiFi

```mermaid
sequenceDiagram
    participant C as zl-net / settings
    participant N as zl-netd
    participant K as kernel (nl80211, mac80211)
    participant AP as WiFi AP
    C->>N: CONNECT wlan0 MeraWiFi
    N->>K: NL80211_CMD_CONNECT (scan ka sabse tez BSS)
    K->>AP: auth, assoc
    AP-->>K: OK
    K-->>N: CONNECT event (status 0), carrier aaya
    N->>AP: DHCP (wahi purana raasta)
    AP-->>N: IP, gateway, DNS
    AP--)K: deauth (nikala)
    K-->>N: DISCONNECT event, carrier gaya
    N->>N: address hata, 1 s baad phir judo
```

- WiFi interface ko bhi baaki interfaces jaisa sambhalta hai: kernel associate kar le tab carrier aata hai, tab DHCP. Isliye WiFi chhoote to address turant hat jaata hai.
- **Yaad rakha network:** `--wifi` ya `CONNECT` ke baad chhoota (AP ne nikala, signal gaya) to 1 s baad khud phir judta hai. `DISCONNECT` ke baad nahi.
- Halat ki line mein WiFi ka hissa: `wifi connected ssid ... bssid ... freq 2412 signal_dbm -30 scans connects fails reconnects disconnects`.
- `RESULTS`: `bss MAC freq F signal_dbm S sec open|wpa2 ssid NAAM`. Password wale network pe `CONNECT` abhi `needs_psk` deta hai.
- Kernel ka apna SME (`NL80211_CMD_CONNECT`) khule network ka auth/assoc karta hai, isliye wpa_supplicant ki zaroorat nahi. WPA2 ke liye 4-way handshake chahiye: wo agla kadam.

- **Halat** (`/run/zl/net`, `zl-net`): `iface eth0 state bound carrier 1 mac ... ip 10.0.2.15/24 gw 10.0.2.2 dns 10.0.2.3 server ... lease_s left_s discovers offers acks naks renews rebinds expires carrier_lost binds time_to_ip_ms`.
- **Ijazat:** `STATUS` sab padh sakte hain; `DOWN`/`UP`/`RENEW` sirf root (zl-init ya settings service), `SO_PEERCRED` se.
- **Carrier gaya** (cable nikla, WiFi chhoota): address aur route turant hate, taaki apps purane raaste pe na atkein. Wapas aane pe DISCOVER mein pichhla IP hi maanga jaata hai.
- **zl-netd band:** apne lagaye address aur route hata deta hai.
- **DNS:** `/run/zl/resolv.conf` (saare bound interfaces ke servers, ek baar). `/etc/resolv.conf` ko us file ka symlink banao.

## Test

```sh
make test      # root chahiye: network namespace + veth
```

PC aur QEMU arm64 (test kernel, `zl.test=net`, `ZL_NET=1`): zl-net-test 10/10, aur QEMU ke asli virtio NIC pe QEMU ke DHCP se 10.0.2.15 mila. zl-wifi-test 8/8 sirf QEMU mein (nakli radios test kernel mein hain, PC pe SKIP). [result](../../kernel/qemu/results/2026-12-27-zl-netd.md)

**Aage:** WPA2/WPA3 (password wale network), Bluetooth (HCI), IPv6 (SLAAC), aur kaunsa interface pehle (WiFi vs mobile data) ka policy.

Wapas: [architecture/](../../README.md)
