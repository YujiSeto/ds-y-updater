#include <errno.h>
#include <stddef.h>
#include <sys/time.h>
#include <time.h>

struct passwd;

// Weak POSIX shims for BlocksDS v1.16 + newer blocksds-libcurl / blocksds-mbedtls packages.
// Automatically superseded if a newer libnds provides strong definitions.

__attribute__((weak))
int clock_gettime(clockid_t clk_id, struct timespec* tp)
{
    (void)clk_id;
    if (!tp)
    {
        errno = EFAULT;
        return -1;
    }
    struct timeval tv;
    if (gettimeofday(&tv, NULL) != 0)
    {
        tp->tv_sec = time(NULL);
        tp->tv_nsec = 0;
        return 0;
    }
    tp->tv_sec = tv.tv_sec;
    tp->tv_nsec = tv.tv_usec * 1000L;
    return 0;
}

__attribute__((weak))
int getpwuid_r(unsigned int uid, struct passwd* pwd, char* buf, size_t buflen, struct passwd** result)
{
    (void)uid;
    (void)pwd;
    (void)buf;
    (void)buflen;
    if (result) *result = NULL;
    return ENOENT;
}
