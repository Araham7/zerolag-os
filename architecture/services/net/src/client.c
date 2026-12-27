/* client.c: zl-netd ke control socket pe ek kaam (zl-net CLI, settings, tests) */
#define _GNU_SOURCE
#include "zl_net.h"
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

int zl_net_cmd(const char *sock, const char *cmd, char *out, size_t cap)
{
	if (cap) out[0] = 0;
	int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	if (fd < 0) return -errno;
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", sock ? sock : ZL_NET_SOCK);
	if (connect(fd, (struct sockaddr *)&a, sizeof a) || send(fd, cmd, strlen(cmd), MSG_NOSIGNAL) < 0) { int e = -errno; close(fd); return e; }
	struct pollfd pf = { fd, POLLIN, 0 };
	if (poll(&pf, 1, 2000) <= 0) { close(fd); return -ETIMEDOUT; }
	ssize_t n = recv(fd, out, cap ? cap - 1 : 0, 0);
	close(fd);
	if (n < 0) return -errno;
	out[n] = 0;
	if (!strncmp(out, "ERR", 3)) return strstr(out, "denied") ? -EPERM : strstr(out, "no_iface") ? -ENOENT : -EINVAL;
	return 0;
}
