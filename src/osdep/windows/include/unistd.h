#ifndef ATHRILL_WINDOWS_UNISTD_H
#define ATHRILL_WINDOWS_UNISTD_H

#include <io.h>
#include <process.h>
#include <BaseTsd.h>
#include <stdio.h>
#include <sys/types.h>	/* off_t */

#ifndef _SSIZE_T_DEFINED
#define _SSIZE_T_DEFINED
typedef SSIZE_T ssize_t;
#endif

/*
 * read() and write() are not renamed: the UCRT declares the POSIX names
 * itself, and a read/write macro would also rename struct members such as
 * AthrillDeviceMmioOps.read in every file that includes this header.
 */
#define access _access
#define close _close
#define isatty _isatty
#define lseek _lseek
#define unlink _unlink

#ifndef STDIN_FILENO
#define STDIN_FILENO 0
#endif
#ifndef STDOUT_FILENO
#define STDOUT_FILENO 1
#endif
#ifndef STDERR_FILENO
#define STDERR_FILENO 2
#endif

/* pread/pwrite through the file position: callers use them single-threaded per descriptor. */
static __inline ssize_t pread(int fd, void *buf, size_t count, __int64 offset)
{
	if (_lseeki64(fd, offset, SEEK_SET) < 0) {
		return -1;
	}
	return (ssize_t)_read(fd, buf, (unsigned int)count);
}

static __inline ssize_t pwrite(int fd, const void *buf, size_t count, __int64 offset)
{
	if (_lseeki64(fd, offset, SEEK_SET) < 0) {
		return -1;
	}
	return (ssize_t)_write(fd, buf, (unsigned int)count);
}

static __inline int ftruncate(int fd, __int64 length)
{
	return (_chsize_s(fd, length) == 0) ? 0 : -1;
}

#endif /* ATHRILL_WINDOWS_UNISTD_H */
