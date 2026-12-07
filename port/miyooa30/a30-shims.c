/*
 * a30-shims.c -- Miyoo A30 runtime shims.
 *
 * The A30 ships glibc 2.23 on a Linux 3.4 kernel: no getentropy() symbol and
 * no getrandom(2) syscall.  The GCC 13 static libstdc++.a (built against the
 * glibc 2.28 sysroot) references getentropy@GLIBC_2.25 from its
 * <random>/random_device support code, which would make the binary refuse to
 * start on the device ("version `GLIBC_2.25' not found").
 *
 * This definition satisfies that reference at static link time and implements
 * the documented getentropy(3) contract on top of /dev/urandom, which the A30
 * kernel does provide.
 */
#include <fcntl.h>
#include <unistd.h>
#include <stddef.h>
#include <errno.h>

int getentropy(void *buf, size_t n) {
    if (n == 0) return 0;
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) return -1;
    unsigned char* p = (unsigned char*)buf;
    size_t off = 0;
    while (off < n) {
        ssize_t r = read(fd, p + off, n - off);
        if (r < 0) { if (errno == EINTR) continue; close(fd); return -1; }
        if (r == 0) { close(fd); errno = EIO; return -1; }
        off += (size_t)r;
    }
    close(fd);
    return 0;
}
