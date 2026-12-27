# services/net/: zl-netd (network manager) aur zl-btd (Bluetooth)

zl-netd ZeroLag ka chhota network manager hai: interfaces ko up karna, DHCP se IP lena, gateway aur DNS lagana, aur cable/WiFi jaane-aane pe sab theek rakhna. Kernel se seedha rtnetlink (bina libnl), apna DHCPv4 client, ek hi thread. Ye housekeeping CPUs pe chalta hai, RT CPUs pe kabhi nahi: network ka IRQ bhi housekeeping pe (`irqaffinity`), taaki network ka kaam audio/touch ko na chhue.

**Abhi kya bana hai (2026-12-27):** wired, virtio aur USB ethernet (naya interface aaye to khud sambhal leta hai), aur WiFi: kernel ke nl80211 se seedha (bina libnl), scan, khule aur password wale (WPA2-PSK) network se judna, chhoote to khud phir judna. WPA2 ka 4-way handshake aur uski crypto apni (bina wpa_supplicant, bina OpenSSL). Bluetooth alag chhote daemon `zl-btd` mein (neeche). Phone ka WiFi chip: SDM845 pe WCN3990, mainline ath10k driver, firmware chahiye.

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
| [`include/zl_wpa.h`](include/zl_wpa.h), [`src/wpa.c`](src/wpa.c) | WPA2-PSK 4-way handshake dono taraf (phone; aur tests ke liye AP), replay se bachav |
| [`src/wpa_crypto.c`](src/wpa_crypto.c) | SHA-1, HMAC-SHA1, PBKDF2, 802.11 PRF, AES-128, AES key wrap, bina OpenSSL |
| [`src/dhcp.c`](src/dhcp.c) | DHCPv4 packet banana aur padhna (RFC 2131/2132), tooti packet pe mana |
| [`src/zl_netd.c`](src/zl_netd.c) | daemon: har interface ki state machine, poll loop, status file, `/run/zl/resolv.conf`, control socket |
| [`src/client.c`](src/client.c), [`zl-net.c`](zl-net.c) | control socket ka client aur `zl-net` CLI |
| [`tests/zl-net-test.c`](tests/zl-net-test.c) | 10 tests: alag network namespace, veth jodi, test ka apna DHCP server |
| [`tests/zl-wifi-test.c`](tests/zl-wifi-test.c) | 12 tests: nakli WiFi radios (mac80211_hwsim), doosre radio pe test ka chhota AP (bina hostapd), pehle khula phir WPA2 |
| [`include/zl_bt.h`](include/zl_bt.h), [`src/zl_btd.c`](src/zl_btd.c), [`zl-bt.c`](zl-bt.c) | zl-btd: Bluetooth mgmt interface, control socket, CLI |
| [`tests/zl-bt-test.c`](tests/zl-bt-test.c) | 10 tests: nakli Bluetooth controller (`/dev/vhci`), test hi controller ka firmware |
| [`tests/zl-wpa-test.c`](tests/zl-wpa-test.c) | 18 tests: crypto ke standard test vectors (FIPS 180-4, RFC 2202, RFC 6070, 802.11i, FIPS-197, RFC 3394), handshake, galat password, replay, kharab frames |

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
zl-net connect wlan0 MeraWiFi --psk "mera password"         # WPA2 (root)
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
- `RESULTS`: `bss MAC freq F signal_dbm S sec open|wpa2 ssid NAAM`. Password wale network pe bina password `CONNECT` `needs_psk` deta hai.
- Kernel ka apna SME (`NL80211_CMD_CONNECT`) auth/assoc karta hai. WPA2 mein zl-netd CONNECT ke saath RSN IE aur ciphers (CCMP, PSK) deta hai aur kernel se data port band rakhne ko kehta hai (`CONTROL_PORT`).

### WPA2 (password wala network)

```mermaid
sequenceDiagram
    participant N as zl-netd
    participant K as kernel
    participant AP as AP
    N->>N: PMK = PBKDF2(password, SSID, 4096)
    N->>K: CONNECT (RSN IE, CCMP, PSK, port band)
    K->>AP: auth, assoc
    AP->>N: EAPOL msg1 (ANonce)
    N->>AP: msg2 (SNonce, MIC)
    AP->>N: msg3 (GTK, KEK se wrap, MIC)
    N->>AP: msg4 (MIC)
    N->>K: TK (pairwise) + GTK (group) keys, port kholo
    N->>AP: ab DHCP (encrypted)
```

- **Password kahin nahi rakhta:** `CONNECT` aate hi password + SSID se PMK banta hai, password memory se mita diya jaata hai; keys kernel ko dene ke baad unki copy bhi. Halat mein password ya key kabhi nahi dikhti.
- **Port khulne ke baad hi DHCP:** handshake poora hone tak zl-netd DHCP nahi bhejta.
- **Galat password:** handshake 5 s mein na ho to disconnect, 3 s baad phir; 3 baar fail ho to ruk jaata (galat password se baar baar nahi judta). Halat: `wpa_fail`.
- **Replay se bachav:** EAPOL ka replay counter hamesha badhna chahiye, isliye dobara aaya msg3 keys dobara nahi lagwata (KRACK jaisa hamla).
- Halat mein: `sec wpa2 port khula|band wpa_ok N wpa_fail N`.
- Abhi WPA2-PSK + CCMP. WPA3 (SAE) aur enterprise (802.1X) aage.

- **Halat** (`/run/zl/net`, `zl-net`): `iface eth0 state bound carrier 1 mac ... ip 10.0.2.15/24 gw 10.0.2.2 dns 10.0.2.3 server ... lease_s left_s discovers offers acks naks renews rebinds expires carrier_lost binds time_to_ip_ms`.
- **Ijazat:** `STATUS` sab padh sakte hain; `DOWN`/`UP`/`RENEW` sirf root (zl-init ya settings service), `SO_PEERCRED` se.
- **Carrier gaya** (cable nikla, WiFi chhoota): address aur route turant hate, taaki apps purane raaste pe na atkein. Wapas aane pe DISCOVER mein pichhla IP hi maanga jaata hai.
- **zl-netd band:** apne lagaye address aur route hata deta hai.
- **DNS:** `/run/zl/resolv.conf` (saare bound interfaces ke servers, ek baar). `/etc/resolv.conf` ko us file ka symlink banao.

## Bluetooth: zl-btd

zl-btd kernel ke Bluetooth management interface (`HCI_CHANNEL_CONTROL`, wahi jo BlueZ ka bluetoothd use karta hai) se seedha baat karta hai, bina BlueZ. Controller (HCI), L2CAP aur pairing ka bhaari kaam kernel karta hai; zl-btd policy aur halat rakhta hai. Phone pe WCN3990 ka Bluetooth hissa kernel ke `hci_qca` driver se aata hai aur wahi interface bolta hai.

```mermaid
flowchart LR
    CLI["zl-bt / settings"] -->|"/run/zl/bt.sock"| BTD["zl-btd"]
    BTD <-->|"mgmt: power, naam, scan,<br/>device mila, controller aaya/gaya"| K["kernel Bluetooth<br/>(HCI, L2CAP, SMP)"]
    K <-->|"HCI commands/events"| C["controller<br/>(phone: WCN3990; test: /dev/vhci)"]
```

```sh
zl-btd [--power] [--name "ZeroLag phone"]   # controller aate hi power + naam (dobara aaye tab bhi)
zl-bt                                       # halat + mile hue devices
zl-bt power on|off | name NAAM | discoverable on|off | scan | scan-stop   # root
```

- Halat (`/run/zl/bt`): `controller hci0 addr ... powered connectable discoverable bredr le scanning name ... devices N` aur har device: `device ADDR rssi R class C name NAAM` (rssi 127 = controller ne nahi bataya).
- Scan (BR/EDR inquiry): naam pata na ho to kernel se naam poochhwata hai (`CONFIRM_NAME`), isliye list mein naam aur class dono.
- Controller hat jaaye (USB nikla, firmware crash) to `controller none`; wapas aaye to zl-btd khud power aur naam lagata hai.
- Ijazat: `STATUS`/`DEVICES` sab; badlaav sirf root.
- **Aage:** pairing (SSP, kernel ka SMP), audio (A2DP/HFP, zl-audiod ke saath), BLE scan/advertise.

## Test

```sh
make test      # root chahiye: network namespace + veth
```

zl-bt-test: test khud nakli controller ka "firmware" hai (`/dev/vhci`): kernel ke HCI commands ka jawab deta hai aur scan pe do nakli devices dikhata hai. Sirf QEMU (test kernel, `zl.test=bt`), 10/10.

PC aur QEMU arm64 (test kernel, `zl.test=net`, `ZL_NET=1`): zl-net-test 10/10, aur QEMU ke asli virtio NIC pe QEMU ke DHCP se 10.0.2.15 mila. zl-wpa-test 18/18 PC aur QEMU pe. zl-wifi-test 12/12 sirf QEMU mein (nakli radios test kernel mein hain, PC pe SKIP). [result](../../kernel/qemu/results/2026-12-27-zl-netd.md)

**Aage:** WPA3 (SAE), Bluetooth pairing aur audio, IPv6 (SLAAC), aur kaunsa interface pehle (WiFi vs mobile data) ka policy.

Wapas: [architecture/](../../README.md)
