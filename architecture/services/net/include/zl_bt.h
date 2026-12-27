/* zl_bt.h: zl-btd, ZeroLag ka chhota Bluetooth daemon. Kernel ka Bluetooth management interface
 * (HCI_CHANNEL_CONTROL, wahi jo BlueZ ka bluetoothd use karta hai) seedha, bina BlueZ. Kernel
 * controller (HCI), L2CAP aur pairing ka bhaari kaam karta hai; zl-btd policy aur halat rakhta hai.
 *
 * Control socket (SOCK_SEQPACKET, /run/zl/bt.sock):
 *   STATUS | DEVICES                      -> halat (sab padh sakte)
 *   POWER on|off | NAME text | DISCOVERABLE on|off | SCAN | SCAN_STOP   (root)
 */
#ifndef ZL_BT_H
#define ZL_BT_H
#include <stddef.h>

#define ZL_BT_SOCK   "/run/zl/bt.sock"
#define ZL_BT_STATUS "/run/zl/bt"

int zl_btd_main(int argc, char **argv);
int zl_bt_cmd(const char *sock, const char *cmd, char *out, size_t cap);   /* 0 = OK; -EPERM, -ENODEV, -EINVAL */
#endif
