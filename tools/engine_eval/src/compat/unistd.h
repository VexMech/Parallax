// Windows-only stand-in for the POSIX calls in the fork's reconstruction/paging_store.h
// (mkstemp, unlink, fcntl FD_CLOEXEC, pread, pwrite, close), so core.cc compiles with MSVC.
// Only on the include path of the Windows harness build; Android builds use the real headers.
// The paging file is opened with _O_TEMPORARY (deleted on close), so unlink() of it is a no-op.
#pragma once
#ifdef _WIN32
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

typedef intptr_t ssize_t;
#ifndef F_GETFD
#define F_GETFD 1
#define F_SETFD 2
#define FD_CLOEXEC 1
#endif

static inline int fcntl(int, int, ...) { return 0; }

static inline int mkstemp(char* path) {
    if (_mktemp_s(path, strlen(path) + 1) != 0) return -1;
    return _open(path, _O_CREAT | _O_EXCL | _O_RDWR | _O_BINARY | _O_TEMPORARY, _S_IREAD | _S_IWRITE);
}

static inline int unlink(const char*) { return 0; }  // _O_TEMPORARY removes the file on close
static inline int close(int fd) { return _close(fd); }

static inline ssize_t pread(int fd, void* buf, size_t n, long long offset) {
    if (_lseeki64(fd, offset, SEEK_SET) < 0) return -1;
    return _read(fd, buf, (unsigned)n);
}

static inline ssize_t pwrite(int fd, const void* buf, size_t n, long long offset) {
    if (_lseeki64(fd, offset, SEEK_SET) < 0) return -1;
    return _write(fd, buf, (unsigned)n);
}
#endif
