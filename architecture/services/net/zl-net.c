/* zl-net: zl-netd ka CLI.
 *   zl-net                 halat (har interface: state, IP, gateway, DNS, lease)
 *   zl-net down IFACE | up IFACE | renew IFACE   (root)
 *   zl-net scan IFACE (root) | zl-net results IFACE | zl-net disconnect IFACE (root)
 *   zl-net connect IFACE SSID [--psk PASSWORD]   (root; --psk = WPA2)
 * Env: ZL_NET_SOCK */
#include "zl_net.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
	const char *sock = getenv("ZL_NET_SOCK");
	char cmd[160], out[4096];
	if (argc == 1) snprintf(cmd, sizeof cmd, "STATUS");
	else if (argc == 3 && (!strcmp(argv[1], "down") || !strcmp(argv[1], "up") || !strcmp(argv[1], "renew") || !strcmp(argv[1], "scan")
	                       || !strcmp(argv[1], "results") || !strcmp(argv[1], "disconnect"))) {
		snprintf(cmd, sizeof cmd, "%s %s", argv[1], argv[2]);
		for (char *c = cmd; *c && *c != ' '; c++) *c = (char)toupper((unsigned char)*c);
	} else if (argc >= 4 && !strcmp(argv[1], "connect")) {
		/* zl-net connect IFACE SSID [--psk PASSWORD]: SSID mein space ho sakta, password ke liye --psk */
		int o = snprintf(cmd, sizeof cmd, "CONNECT %s", argv[2]);
		int i = 3;
		for (; i < argc && strcmp(argv[i], "--psk") && o < (int)sizeof cmd; i++) o += snprintf(cmd + o, sizeof cmd - (size_t)o, " %s", argv[i]);
		if (i + 1 < argc && !strcmp(argv[i], "--psk")) o += snprintf(cmd + o, sizeof cmd - (size_t)o, "\n%s", argv[i + 1]);
		else if (i < argc) { fprintf(stderr, "zl-net: --psk ke baad password\n"); return 2; }
	} else { fprintf(stderr, "zl-net\nzl-net down|up|renew|scan|results|disconnect IFACE\nzl-net connect IFACE SSID [--psk PASSWORD]\n"); return 2; }
	int e = zl_net_cmd(sock, cmd, out, sizeof out);
	fputs(out, e ? stderr : stdout);
	if (out[0] && out[strlen(out) - 1] != '\n') fputc('\n', e ? stderr : stdout);
	return e ? 1 : 0;
}
