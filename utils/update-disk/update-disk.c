/**
 * compile using:
 *   cc -O3 -std=c99 -DNDEBUG=1 -o update-disk update-disk.c
 *
 */

/* enable clock_gettime, fseeko */
#define _POSIX_C_SOURCE 200112L

/* enable large file support */
#define _LARGEFILE_SOURCE 1
#define _FILE_OFFSET_BITS 64
/* define for enabling large file support on AIX */
#define _LARGE_FILES 1

#include <assert.h>
#include <fcntl.h>
#include <math.h>
#include <stdalign.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define PROGRAM "update-disk"
#define VERSION "0.1.0"
#define USAGE "[-h] [-V] [-v] source dest"

#define FBUFSIZ 65536

#define MIN(a, b) (a < b ? a : b)
#define VERBRK do { if (verbose) { fprintf(stdout, "\n"); } } while (0)


#if defined(__ALTIVEC__)

#warning Enabling AltiVec optimizations.

#include <altivec.h>

#define ALIGN_REQUIREMENT 16

static inline off_t find_difference(const unsigned char *a, const unsigned char *b, size_t n) {
	off_t i;
	vector unsigned char va, vb;

	assert(0 == (uintptr_t)a % ALIGN_REQUIREMENT);
	assert(0 == (uintptr_t)b % ALIGN_REQUIREMENT);

	for (i = 0; i + ALIGN_REQUIREMENT < n; i += ALIGN_REQUIREMENT) {
		va = vec_ld(0, a+i);
		vb = vec_ld(0, b+i);
		if (!vec_all_eq(va, vb)) {
			goto diff_found;
		}
	}

  diff_found:
	for (; i < n; ++i) {
		if (a[i] != b[i]) {
			return i;
		}
	}

	return -1;
}

#else

#ifdef __alignof_is_defined
#define ALIGN_REQUIREMENT _Alignof(unsigned int)
#else
#define ALIGN_REQUIREMENT 8
#endif

static inline off_t find_difference(const unsigned char *a, const unsigned char *b, size_t n) {
	off_t i;
	size_t n_i;
	unsigned int *a_i, *b_i;

	assert(0 == (uintptr_t)a % ALIGN_REQUIREMENT);
	assert(0 == (uintptr_t)b % ALIGN_REQUIREMENT);

	a_i = (unsigned int *)a;
	b_i = (unsigned int *)b;
	n_i = n / sizeof(a_i[0]);

	for (i = 0; i < n_i; ++i) {
		if (a_i[i] != b_i[i]) {
			goto diff_found;
		}
	}

  diff_found:
	i *= sizeof(a_i[0]);

	for (; i < n; ++i) {
		if (a[i] != b[i]) {
			return i;
		}
	}

	return -1;
}

#endif


void help() {
	printf("usage: %s %s\n", PROGRAM, USAGE);
	printf("\nOPTIONS:\n");
	printf("  -h    show this help message and exit\n");
	printf("  -n    don't modify the output file (dry-run)\n");
	printf("  -V    show the version of this program and exit\n");
	printf("  -v    enable verbose mode, i.e. show progress\n");
	printf("\n");
}

static struct timespec startts;

void start_copy() {
	clock_gettime(CLOCK_MONOTONIC, &startts);
}

void report_status(size_t pbytes, size_t wbytes, _Bool dry_run) {
	static const char *units2[] = { "", "ki", "Mi", "Gi", "Ti" };

	struct timespec ts;
	double runtime;
	const char *mod_string;
	size_t sbytes;
	unsigned long punit, wunit, sunit;

	mod_string = dry_run ? "differ" : "written";

	clock_gettime(CLOCK_MONOTONIC, &ts);
	runtime = (ts.tv_sec + (ts.tv_nsec / 1e9)) - (startts.tv_sec + (startts.tv_nsec / 1e9));

	sbytes = (0 < runtime) ? (pbytes / runtime) : 0;

	punit = pbytes > 0 ? MIN(4, (int)(log10(pbytes) / 3)) : 0;
	wunit = wbytes > 0 ? MIN(4, (int)(log10(wbytes) / 3)) : 0;
	sunit = sbytes > 0 ? MIN(4, (int)(log10(sbytes) / 3)) : 0;

	fprintf(stderr, "\r%zu bytes (%.1f %sB) processed, %zu bytes (%.1f %sB) %s, %.0f s, %.1f %sB/s",
			pbytes,
			(punit ? (pbytes/pow(1024., punit)) : pbytes), units2[punit],
			wbytes,
			(wunit ? (wbytes/pow(1024., wunit)) : wbytes), units2[wunit],
			mod_string,
			runtime,
			(sunit ? (sbytes/pow(1024., sunit)) : sbytes), units2[sunit]);
	fflush(stderr);
}

int main(int argc, char *argv[]) {
	int c;
	_Bool dry_run;
	_Bool verbose;
	int error;
	clock_t last_status;

	const char *srcpath, *dstpath;
	FILE *srcf, *dstf;
	int dstfd;
	off_t srcp, dstp;
	size_t srcchars, dstchars, bwritten;

#ifdef __alignas_is_defined
	_Alignas(ALIGN_REQUIREMENT) unsigned char srcbuf[FBUFSIZ], dstbuf[FBUFSIZ];
#else
#warning _Alignas is not supported by this compiler, trying to hack around it...
	unsigned char _srcbuf[FBUFSIZ+ALIGN_REQUIREMENT], _dstbuf[FBUFSIZ+ALIGN_REQUIREMENT];
	unsigned char *srcbuf, *dstbuf;
	srcbuf = (unsigned char *)((uintptr_t)(_srcbuf + (ALIGN_REQUIREMENT-1)) & -ALIGN_REQUIREMENT);
	dstbuf = (unsigned char *)((uintptr_t)(_dstbuf + (ALIGN_REQUIREMENT-1)) & -ALIGN_REQUIREMENT);
#endif

	assert(0 == (uintptr_t)srcbuf % ALIGN_REQUIREMENT);
	assert(0 == (uintptr_t)dstbuf % ALIGN_REQUIREMENT);

	dry_run = false;
	error = 0;
	verbose = false;
	last_status = 0L;

	srcpath = NULL;
	dstpath = NULL;
	srcf = NULL;
	dstf = NULL;
	srcp = 0;
	dstp = 0;
	bwritten = 0;

	/* option parsing */

	while ((c = getopt(argc, argv, "hnvV")) != -1) {
		switch (c) {
		case 'h':
			help();
			return 0;
		case 'n':
			dry_run = true;
			break;
		case 'v':
			verbose = true;
			break;
		case 'V':
			printf("%s %s\n", PROGRAM, VERSION);
			return 0;
		case '?':
			error = 2;
			goto exit;
			break;
		}
	}

	/* positional arguments */
	if (optind < argc) {
		srcpath = argv[optind];
		++optind;

		if (srcpath[0] == '-' && srcpath[1] == 0) {
			srcf = stdin;
		} else {
			srcf = fopen(srcpath, "rb");
			if (NULL == srcf) {
				perror(srcpath);
				error = 1;
				goto exit;
			}
			fseeko(srcf, 0, SEEK_SET);
		}
	} else {
		error = 2;
		goto exit;
	}
	if (optind < argc) {
		dstpath = argv[optind];
		++optind;

		dstfd = open(dstpath, O_RDWR | O_CREAT, 0666);
		if (0 > dstfd) {
			perror(dstpath);
			error = 1;
			goto exit;
		}
		dstf = fdopen(dstfd, "r+b");
		if (NULL == dstf) {
			perror(dstpath);
			error = 1;
			goto exit;
		}
	} else {
		error = 2;
		goto exit;
	}
	if (optind < argc) {
		error = 2;
		goto exit;
	}

	start_copy();

	while (!feof(srcf)) {
		off_t i, p;
		size_t l;

		srcchars = fread(srcbuf, sizeof(srcbuf[0]), FBUFSIZ, srcf);
		dstchars = fread(dstbuf, sizeof(dstbuf[0]), FBUFSIZ, dstf);

		l = MIN(srcchars, dstchars);

#define CMPBLKSIZ 512
		_Static_assert(0 == CMPBLKSIZ % ALIGN_REQUIREMENT);
		for (i = 0; i < l; i += CMPBLKSIZ) {
			size_t nbytes_in_blk = MIN(CMPBLKSIZ, l - i*CMPBLKSIZ);

			if (0 > find_difference(&srcbuf[i], &dstbuf[i], nbytes_in_blk)) {
				continue;
			}

			if (!dry_run) {
				ssize_t n;
				n = pwrite(dstfd, &srcbuf[i], nbytes_in_blk, (dstp + i));
				if (0 > n || n < nbytes_in_blk) {
					VERBRK;
					fprintf(stderr, "error: could not write to destination file\n");
					perror("pwrite");
					error = 1;
					goto exit;
				}
				bwritten += (size_t)n;
			} else {
				bwritten += (size_t)nbytes_in_blk;
			}
		}

		if (srcchars > dstchars) {
			/* source has grown */
			ssize_t n;
			size_t m;

			m = (sizeof(srcbuf[0]) * (srcchars - dstchars));

			if (!dry_run) {
				n = pwrite(dstfd, &srcbuf[dstchars], m, (dstp+dstchars));
				if (0 > n || (size_t)n != m) {
					VERBRK;
					fprintf(stderr, "error: could not write to destination file\n");
					error = 1;
					goto exit;
				}
			} else {
				n = m;
			}

			bwritten += (size_t)n;
			dstchars += (size_t)n;
		} else if (srcchars < dstchars) {
			off_t o;
			o = (dstp + srcchars);
			if (!dry_run) {
				if (fflush(dstf)) {
					VERBRK;
					perror("fflush(dst)");
					error = 1;
					goto exit;
				}
				if (ftruncate(dstfd, o)) {
					VERBRK;
					perror("truncate(dst)");
					error = 1;
					goto exit;
				}
			}
			fseeko(dstf, o, SEEK_SET);
			dstchars = srcchars;
		}

		srcp += srcchars;
		dstp += dstchars;

		if (verbose) {
			clock_t now;
			now = clock();
			if (0 == last_status || 1 <= (now - last_status)/CLOCKS_PER_SEC) {
				report_status(dstp, bwritten, dry_run);
				last_status = now;
			}
		}
	}
	if (verbose) {
		report_status(dstp, bwritten, dry_run);
		last_status = clock();
	}
	VERBRK;

  exit:
	if (2 == error) {
		/* usage error */
		fprintf(stderr, "usage: %s %s\n", PROGRAM, USAGE);
	}

	if (dstf != NULL) {
		fclose(dstf);
	}
	if (srcf != NULL && srcf != stdin) {
		fclose(srcf);
	}

	return error;
}
