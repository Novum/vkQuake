/* A headless server for the mannequin bridge: one mannequin on a flat floor,
 * driven over a local TCP socket by a trainer. It is a test tool and a
 * stand-in for the engine until the bridge runs inside the server loop. */
#ifdef _WIN32
int main (void)
{
	return 2; /* not built on Windows: the trainer bridge is a Linux tool */
}
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "mannequin_bridge.h"

static int ReadAll (int fd, unsigned char *buf, size_t n)
{
	size_t got = 0;
	while (got < n)
	{
		ssize_t r = read (fd, buf + got, n - got);
		if (r <= 0) return 0;
		got += (size_t)r;
	}
	return 1;
}

static int WriteAll (int fd, const unsigned char *buf, size_t n)
{
	size_t sent = 0;
	while (sent < n)
	{
		ssize_t r = write (fd, buf + sent, n - sent);
		if (r <= 0) return 0;
		sent += (size_t)r;
	}
	return 1;
}

int main (int argc, char **argv)
{
	const int port = argc > 1 ? atoi (argv[1]) : 7890;
	const int listen_fd = socket (AF_INET, SOCK_STREAM, 0);
	if (listen_fd < 0) return 1;
	{
		int one = 1;
		setsockopt (listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof (one));
	}
	struct sockaddr_in addr;
	memset (&addr, 0, sizeof (addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl (INADDR_LOOPBACK);
	addr.sin_port = htons ((uint16_t)port);
	if (bind (listen_fd, (struct sockaddr *)&addr, sizeof (addr)) < 0 || listen (listen_fd, 1) < 0) return 1;

	mannequin_env_t env;
	MannequinEnv_Init (&env, 0, 1.0f / 60.0f);
	for (;;)
	{
		const int fd = accept (listen_fd, NULL, NULL);
		if (fd < 0) continue;
		for (;;)
		{
			unsigned char cmd;
			if (!ReadAll (fd, &cmd, 1)) break;
			size_t		 req_size = 1;
			if (cmd == MANNEQUIN_BRIDGE_STEP) req_size = MannequinBridge_StepRequestSize ();
			unsigned char req[1 + MANNEQUIN_ACT_DIM * 4];
			req[0] = cmd;
			if (req_size > 1 && !ReadAll (fd, req + 1, req_size - 1)) break;
			unsigned char rsp[1024];
			size_t		 rsp_len = 0;
			if (MannequinBridge_Handle (&env, req, req_size, rsp, sizeof (rsp), &rsp_len) && rsp_len && !WriteAll (fd, rsp, rsp_len)) break;
			if (cmd == MANNEQUIN_BRIDGE_CLOSE) break;
		}
		close (fd);
	}
	return 0;
}
#endif
