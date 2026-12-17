#if defined(__linux__)

#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <unistd.h>

#ifdef __cplusplus
extern "C" {
#endif

int __ezprot_has_spoof_gadget(const uint8_t *code, size_t len)
{
    if (!code || len < 2U)
    {
        return 0;
    }
    for (size_t i = 0U; i + 1U < len; ++i)
    {
        if (code[i] == 0xFFU && (code[i + 1U] == 0x23U || code[i + 1U] == 0x27U || code[i + 1U] == 0xE3U))
        {
            return 1;
        }
    }
    return 0;
}

int __ezprot_linux_read_tracer_pid(void)
{
    int fd = open("/proc/self/status", O_RDONLY);
    if (fd < 0)
    {
        return 0;
    }
    char buf[1024];
    const ssize_t n = read(fd, buf, sizeof(buf) - 1U);
    close(fd);
    if (n <= 0)
    {
        return 0;
    }
    buf[n] = '\0';
    const char *needle = "TracerPid:";
    for (ssize_t i = 0; i + 10 < n; ++i)
    {
        int match = 1;
        for (int j = 0; j < 10; ++j)
        {
            if (buf[i + j] != needle[j])
            {
                match = 0;
                break;
            }
        }
        if (match)
        {
            ssize_t k = i + 10;
            while (k < n && (buf[k] == ' ' || buf[k] == '\t'))
            {
                ++k;
            }
            int pid = 0;
            while (k < n && buf[k] >= '0' && buf[k] <= '9')
            {
                pid = pid * 10 + (buf[k] - '0');
                ++k;
            }
            return pid;
        }
    }
    return 0;
}

#ifdef __cplusplus
}
#endif

#endif /* __linux__ */
