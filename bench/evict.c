/* evict.c: drop the given files from the page cache (no root needed for files we can open):
 * fsync + posix_fadvise(DONTNEED). Prints how many pages were resident before/after (mincore). */
#define _GNU_SOURCE
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <stdlib.h>
static long resident(int fd, off_t sz) {
	if (!sz) return 0; void *m = mmap(0, sz, PROT_READ, MAP_SHARED, fd, 0); if (m == MAP_FAILED) return -1;
	long n = (sz + 4095) / 4096, r = 0; unsigned char *v = malloc(n);
	if (!mincore(m, sz, v)) for (long i = 0; i < n; i++) r += v[i] & 1;
	free(v); munmap(m, sz); return r;
}
int main(int argc, char **argv) {
	int quiet = getenv("EVICT_QUIET") != 0;
	for (int i = 1; i < argc; i++) {
		int fd = open(argv[i], O_RDONLY); if (fd < 0) { perror(argv[i]); continue; }
		struct stat st; fstat(fd, &st); if (!S_ISREG(st.st_mode)) { close(fd); continue; }
		long b = resident(fd, st.st_size);
		fdatasync(fd); posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
		long a = resident(fd, st.st_size);
		if (!quiet) printf("%s: %ld -> %ld pages\n", argv[i], b, a);
		close(fd);
	}
	return 0;
}
