/* tsrun.c: start a program and time, from before fork/exec, the frames it commits to Wayland.
 * Works for any client (WAYLAND_DEBUG=1 on stderr), so the same ruler measures every gallery.
 * usage: tsrun SECONDS cmd args...
 * prints: first = first wl_surface.commit that carries a buffer; settled = last commit before the
 * first 400 ms gap without frames (the content finished appearing); MARK lines of the child pass through. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <time.h>
#include <poll.h>
#include <sys/wait.h>

static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
int main(int argc, char **argv) {
	if (argc < 3) return 2;
	double dur = atof(argv[1]) * 1e3;
	int p[2]; if (pipe(p)) return 1;
	double t0 = now_ms();
	char buf[64]; snprintf(buf, sizeof buf, "%.3f", t0); setenv("T0_MS", buf, 1);
	pid_t pid = fork();
	if (!pid) { setenv("WAYLAND_DEBUG", "1", 1); dup2(p[1], 2); close(p[0]); close(p[1]); setpgid(0, 0); execvp(argv[2], argv + 2); _exit(127); }
	close(p[1]);
	FILE *f = fdopen(p[0], "r");
	char *line = NULL; size_t cap = 0;
	int attached[4096] = {0}; double first = 0, last = 0, settled = 0, biggap = 0; int frames = 0, nsettled = 0;
	struct pollfd pfd = { p[0], POLLIN, 0 };
	for (;;) {
		double left = t0 + dur - now_ms(); if (left <= 0) break;
		/* stdio buffer may hold lines; only poll when it is empty */
		if (!__builtin_expect(f->_IO_read_ptr < f->_IO_read_end, 1)) { if (poll(&pfd, 1, (int)left) <= 0) break; }
		if (getline(&line, &cap, f) < 0) break;
		double t = now_ms() - t0;
		if (line[0] != '[' && line[0] != ' ' && line[0] != '\t') { fputs(line, stdout); continue; } /* the child's own messages */
		char *s = strstr(line, "wl_surface#"); if (!s) continue;
		int id = atoi(s + 11) & 4095; char *dot = strchr(s, '.'); if (!dot) continue;
		if (!strncmp(dot, ".attach(wl_buffer", 17)) attached[id] = 1;
		else if (!strncmp(dot, ".commit(", 8) && attached[id]) {
			attached[id] = 0; frames++;
			if (!first) first = t;
			if (!settled && last && t - last > 400) { settled = last; nsettled = frames - 1; }
			if (last && t - last > biggap) biggap = t - last;
			last = t;
		}
	}
	if (!settled) { settled = last; nsettled = frames; }
	printf("RESULT first=%.0f settled=%.0f (frames %d) last=%.0f total_frames=%d\n", first, settled, nsettled, last, frames);
	if (!getenv("TSRUN_KEEP")) { kill(-pid, SIGTERM); usleep(300000); kill(-pid, SIGKILL); }
	return 0;
}
