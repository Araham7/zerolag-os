// zl-ctl.c: zl-init se baat karne wala command (control socket /run/zl/init.sock, sirf root)
//
//   zl-ctl status              har service: STATE, PID, CPU, POLICY, BUDGET, RESTARTS, OVERRUNS, EXIT, MLOCK_KB
//   zl-ctl start NAME          band / failed service chalao (restart aur overrun ginti 0 se)
//   zl-ctl stop NAME           SIGTERM, restart niyam nahi lagta (state "stopped")
//   zl-ctl restart NAME        stop, phir turant start
//
// Exit: 0 = OK, 1 = zl-init ne ERR diya ya socket nahi mila, 2 = galat use.
// Build (static, arm64): aarch64-linux-gnu-gcc -O2 -Wall -static zl-ctl.c -o zl-ctl
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define ZL_CTL_SOCK "/run/zl/init.sock"

int main(int argc, char **argv)
{
	if (argc < 2 || argc > 3 || (argc == 2 && strcmp(argv[1], "status")) || (argc == 3 && !strcmp(argv[1], "status"))) {
		fprintf(stderr, "use: zl-ctl status | start NAME | stop NAME | restart NAME\n");
		return 2;
	}
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof(a.sun_path), "%s", ZL_CTL_SOCK);
	if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof(a))) {
		fprintf(stderr, "zl-ctl: %s: %s (zl-init chal raha hai? root ho?)\n", ZL_CTL_SOCK, strerror(errno));
		return 1;
	}
	char cmd[128];
	int n = snprintf(cmd, sizeof(cmd), "%s%s%s\n", argv[1], argc == 3 ? " " : "", argc == 3 ? argv[2] : "");
	if (write(fd, cmd, n) != n) { fprintf(stderr, "zl-ctl: write: %s\n", strerror(errno)); return 1; }
	char buf[4096], first[4] = "";
	ssize_t r;
	size_t got = 0;
	while ((r = read(fd, buf, sizeof(buf))) > 0) {
		if (got < 3) memcpy(first + got, buf, (size_t)r < 3 - got ? (size_t)r : 3 - got);
		got += r;
		fwrite(buf, 1, r, stdout);
	}
	close(fd);
	return strncmp(first, "ERR", 3) ? 0 : 1;
}
