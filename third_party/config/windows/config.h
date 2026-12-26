/* libusb for MinGW-w64 */
#define DEFAULT_VISIBILITY
#define ENABLE_LOGGING 1
#define PLATFORM_WINDOWS 1
#define PRINTF_FORMAT(a, b) __attribute__((__format__(gnu_printf, a, b)))
#define HAVE_SYS_TIME_H 1
#define HAVE_STRUCT_TIMESPEC 1
#define _WIN32_WINNT 0x0A00
#define LIBUSB_WINDOWS_HOTPLUG 1   /* adapter connection events */
