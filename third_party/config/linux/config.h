/* libusb for Linux without libudev */
#define DEFAULT_VISIBILITY __attribute__((visibility("hidden")))
#define ENABLE_LOGGING 1
#define PLATFORM_POSIX 1
#define PRINTF_FORMAT(a, b) __attribute__((__format__(__printf__, a, b)))
#define HAVE_ASM_TYPES_H 1
#define HAVE_CLOCK_GETTIME 1
#define HAVE_NFDS_T 1
#define HAVE_PIPE2 1
#define HAVE_EVENTFD 1
#define HAVE_TIMERFD 1
#define HAVE_SYS_TIME_H 1
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif
