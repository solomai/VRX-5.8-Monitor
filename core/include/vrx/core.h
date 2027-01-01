/* SPDX-License-Identifier: GPL-2.0-only
 * The boundary of the VRX core. The app and vrx-cli use it; the core has no other entry points.
 *
 * - The first field of every struct holds its size: sizeof on the caller's side. New fields are added only at the end.
 * - The core returns codes; the app adds the words for the user.
 * - Functions may be called from any thread, except vrx_destroy and vrx_on_change (see there).
 */
#ifndef VRX_CORE_H
#define VRX_CORE_H

#include <stdint.h>

#if defined(_WIN32)
#  if defined(VRX_BUILDING_CORE)
#    define VRX_API __declspec(dllexport)
#  else
#    define VRX_API __declspec(dllimport)
#  endif
#else
#  define VRX_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct vrx_core vrx_core;

typedef enum vrx_result {
    VRX_OK = 0,
    VRX_BAD_ARGUMENT = 1, /* null pointer, unknown command or struct size */
    VRX_FAILED = 2        /* the core failed to start */
} vrx_result;

/* SIM and AIR exist only in the development build (VRX_DEV); in a release they give VRX_BAD_ARGUMENT */
typedef enum vrx_source {
    VRX_SOURCE_NONE = 0,
    VRX_SOURCE_SIM = 1, /* one synthetic transmitter, always on the receiver's frequency */
    VRX_SOURCE_FILE = 2, /* IQ recording: PREFIX.cs16 or PREFIX.u64 with PREFIX.json next to it */
    VRX_SOURCE_ADAPTER = 3, /* RTL8812BU, parameters in radio */
    VRX_SOURCE_AIR = 4 /* synthetic air: several transmitters and Wi-Fi, channels switch and get scanned as with an adapter */
} vrx_source;

typedef enum vrx_link {
    VRX_LINK_CLOSED = 0,
    VRX_LINK_OPENING = 1,
    VRX_LINK_RUNNING = 2,
    VRX_LINK_ENDED = 3, /* the file reached its end */
    VRX_LINK_FAILED = 4, /* the reason is in error, it will not go away by itself */
    VRX_LINK_WAITING = 5, /* the adapter cannot be used, the reason is in error. As soon as it goes away, reception starts by itself */
    VRX_LINK_RESTARTING = 6 /* the stream hung or the adapter is reconnecting */
} vrx_link;

typedef enum vrx_error {
    VRX_ERROR_NONE = 0,
    VRX_ERROR_FILE_OPEN = 1,
    VRX_ERROR_FILE_FORMAT = 2,
    VRX_ERROR_INTERNAL = 3,
    VRX_ERROR_NO_ADAPTER = 4,
    VRX_ERROR_NO_DRIVER = 5, /* Windows: the adapter works as Wi-Fi, WinUSB is not installed */
    VRX_ERROR_NO_ACCESS = 6, /* Linux: no permission for the device. Android: the user has not allowed it yet */
    VRX_ERROR_BUSY = 7,      /* another program is using the adapter */
    VRX_ERROR_USB2 = 8,      /* did not switch to USB 3: port, cable or hub */
    VRX_ERROR_ADAPTER = 9    /* found, but does not start */
} vrx_error;

typedef enum vrx_standard { VRX_STANDARD_UNKNOWN = 0, VRX_STANDARD_NTSC = 1, VRX_STANDARD_PAL = 2 } vrx_standard;

typedef enum vrx_antenna {
    VRX_ANTENNA_A = 0,
    VRX_ANTENNA_B = 1,
    VRX_ANTENNA_COMBINED = 2 /* both receivers combined */
} vrx_antenna;

typedef enum vrx_command_type {
    VRX_COMMAND_OPEN = 1,   /* source, path, sim; for the adapter and the air also radio and channel: -1 if there is no
                             * saved channel, then the core searches for a transmitter by itself */
    VRX_COMMAND_CLOSE = 2,
    VRX_COMMAND_PICTURE = 3, /* picture */
    VRX_COMMAND_SIM = 4,     /* sim: change the transmitter on the fly. Only with VRX_DEV */
    VRX_COMMAND_RADIO = 5,   /* radio: rate, gain, exact frequency */
    VRX_COMMAND_USB_CHECK = 6, /* check the port: 20 s on top of viewing, the answer in usb */
    VRX_COMMAND_RECORD_IQ = 7, /* path: write what is received to PREFIX.u64 and .json (320 MB/s), NULL: stop */
    VRX_COMMAND_MAP = 8,       /* map 1: scan all channels without pauses, no video meanwhile. 0: return to the channel */
    VRX_COMMAND_CHANNEL = 9,   /* channel: the user's choice. Closes the map and turns off auto search */
    VRX_COMMAND_SEARCH = 10,   /* search 1: turn on auto search. 0: turn it off, also stops the first search */
    VRX_COMMAND_INTERVAL = 11, /* interval_s: pause between auto search scans, from 1 to 3600 */
    VRX_COMMAND_RECORDING = 12, /* recording: how and where to write. Takes effect from the next recording. The first such command turns on the encoder check */
    VRX_COMMAND_RECORD = 13,   /* record 1: start video recording, 0: stop. The end is always visible from an event */
    VRX_COMMAND_SHOT = 14,     /* save the last frame as PNG. Does nothing without a live picture */
    VRX_COMMAND_ADAPTER = 15   /* adapter: which one to work with if there are several. Takes effect at once and for later opens */
} vrx_command_type;

typedef enum vrx_rate { VRX_RATE_AUTO = 0, VRX_RATE_40 = 1, VRX_RATE_20 = 2 } vrx_rate;

/* USB port check */
typedef enum vrx_usb {
    VRX_USB_UNKNOWN = 0,
    VRX_USB_CHECKING = 1,
    VRX_USB_GOOD = 2,
    VRX_USB_FAIR = 3, /* small losses */
    VRX_USB_POOR = 4  /* does not hold 40 MS/s */
} vrx_usb;

/* What encodes the video, always H.264 */
typedef enum vrx_encoder {
    VRX_ENCODER_NONE = 0, /* still being checked, or none works */
    VRX_ENCODER_SOFTWARE = 1,
    VRX_ENCODER_NVENC = 2,
    VRX_ENCODER_QSV = 3,
    VRX_ENCODER_AMF = 4,
    VRX_ENCODER_VAAPI = 5,
    VRX_ENCODER_MEDIACODEC = 6, /* Android */
    VRX_ENCODER_VIDEOTOOLBOX = 7 /* macOS */
} vrx_encoder;

/* Why recording ended */
typedef enum vrx_stop {
    VRX_STOP_USER = 0,
    VRX_STOP_MAP = 1,       /* the channel map was opened */
    VRX_STOP_CHANNEL = 2,   /* another channel or source */
    VRX_STOP_STANDARD = 3,  /* PAL changed to NTSC or the other way round */
    VRX_STOP_NO_SIGNAL = 4, /* no signal for 60 s */
    VRX_STOP_DISK_FULL = 5,
    VRX_STOP_FAILED = 6     /* the file or the encoder does not work */
} vrx_stop;

/* Why the core is scanning now */
typedef enum vrx_scan {
    VRX_SCAN_NONE = 0,   /* viewing */
    VRX_SCAN_SEARCH = 1, /* looks for the strongest transmitter and switches to it by itself */
    VRX_SCAN_MAP = 2     /* the channel map is open */
} vrx_scan;

/* Channel state on the map */
typedef enum vrx_channel_state {
    VRX_CHANNEL_UNCHECKED = 0,    /* the first pass has not reached it yet */
    VRX_CHANNEL_QUIET = 1,
    VRX_CHANNEL_VIDEO = 2,        /* analog video, lines confirmed */
    VRX_CHANNEL_NEAR = 3,         /* video from an adjacent channel is heard */
    VRX_CHANNEL_DIGITAL = 4,      /* digital video: a flat wide block */
    VRX_CHANNEL_DIGITAL_NEAR = 5,
    VRX_CHANNEL_WIFI = 6
} vrx_channel_state;

typedef struct vrx_sim {
    uint32_t pal;     /* 0: NTSC, 1: PAL */
    uint32_t muted;   /* 1: the transmitter is off, only noise remains */
    double snr_db;    /* within the 40 MHz band */
    double offset_hz; /* transmitter relative to the band center */
} vrx_sim;

typedef struct vrx_picture {
    uint32_t antenna;      /* vrx_antenna */
    uint32_t comb;         /* color comb filter */
    uint32_t smooth_lines; /* line smoothing */
    uint32_t hold_torn;    /* damaged lines and short signal fades are restored from the lines around and the previous frame */
    uint32_t auto_levels;  /* automatic black and white levels */
    uint32_t noise_filter; /* noise reduction, works only together with comb */
    uint32_t weak_signal;  /* pull a weak signal out of noise: the most expensive for the CPU */
    uint32_t sparkles;     /* remove white and black specks */
    uint32_t whole_fields; /* lines come to vrx_read_rows a whole field at a time: no seam between two fields on the screen, 10 ms more latency */
    /* Further only for files: on screen whoever draws does the same. See vrx_colour_matrix */
    uint32_t wide;         /* 0: 4:3, 1: 16:9. For video takes effect from the next file */
    float brightness, contrast, saturation; /* from -1 to 1 */
} vrx_picture;

typedef struct vrx_recording {
    uint32_t kbps;         /* from 500 to 50000 */
    uint32_t before_s;     /* pre-record: the file starts this many seconds before the command, from 0 to 60. The encoder then runs all the time */
    const char *video_dir; /* UTF-8. The folder will be created. Or a content:// address if there is vrx_folder_host. The core makes copies */
    const char *shot_dir;
} vrx_recording;

typedef struct vrx_radio {
    double freq_hz;       /* exact frequency instead of a channel, from 5 to 6.1 GHz. 0: the channel frequency */
    uint32_t rate;        /* vrx_rate */
    uint32_t manual_gain; /* 0: automatic */
    double gain_db;       /* manual, from 0 to 49 */
} vrx_radio;

/* Android: USB devices come only from the system and only after the user's consent, so the core gets them through the app.
 * Called from the adapter thread. */
typedef struct vrx_usb_device {
    char name[64];       /* path by which the system names it: "/dev/bus/usb/001/002" */
    uint32_t vendor, product;
    uint32_t usb3;       /* 1: connected at USB 3 speed */
} vrx_usb_device;

#define VRX_USB_DENIED (-1) /* the user has not allowed it yet */
#define VRX_USB_GONE (-2)   /* already disconnected, or the system does not open it */

typedef struct vrx_usb_host {
    void *user;
    uint32_t (*list)(void *user, vrx_usb_device *out, uint32_t n); /* all connected ones. Returns how many were written, up to n */
    int32_t (*open)(void *user, const char *name);                 /* a usbfs descriptor or VRX_USB_DENIED, VRX_USB_GONE */
    void (*close)(void *user, int32_t fd);
} vrx_usb_host;

/* Folders that Android gives not as a path but as a content:// address. Files in them are created through the system,
   so the app does it. Called from the recording thread. Error: the errno number with a minus sign */
typedef struct vrx_folder_host {
    void *user;
    /* A new file for reading and writing: a descriptor. made: its address, up to n bytes including the terminating zero */
    int32_t (*create)(void *user, const char *folder, const char *name, char *made, uint32_t n);
    void (*close)(void *user, int32_t fd); /* the file is finished. The app closes the descriptor */
    void (*remove)(void *user, const char *file);
    int64_t (*free_bytes)(void *user, const char *folder); /* free space, < 0: unknown */
} vrx_folder_host;

typedef struct vrx_config {
    uint32_t size;
    const char *log_dir; /* UTF-8: log folder, it will be created. NULL: no log. There is one per process */
    const vrx_usb_host *usb; /* NULL: the core looks for devices by itself. vrx_create makes a copy */
    const vrx_folder_host *folders; /* NULL: folders only by path. vrx_create makes a copy, one per process */
    const char *log_about; /* UTF-8: the first lines of this run in the log: versions, system. NULL: only the version of the core */
} vrx_config;

typedef struct vrx_command {
    uint32_t size;
    uint32_t type;    /* vrx_command_type */
    uint32_t source;  /* vrx_source */
    uint32_t loop;    /* file: 1 plays in a loop */
    const char *path; /* UTF-8, the core makes a copy */
    vrx_sim sim;
    vrx_picture picture;
    vrx_radio radio;
    uint32_t map;
    int32_t channel;     /* number in vrx_get_channels */
    uint32_t search;
    uint32_t interval_s;
    vrx_recording recording;
    uint32_t record;
    const char *adapter; /* id from vrx_get_adapters, NULL or empty: any. If there is no such adapter, any as well */
} vrx_command;

typedef struct vrx_state {
    uint32_t size;
    uint32_t source;   /* vrx_source */
    uint32_t link;     /* vrx_link */
    uint32_t error;    /* vrx_error */
    uint32_t signal;   /* 1: there is a video signal */
    uint32_t standard; /* vrx_standard, while there is a signal */
    uint32_t width, height;
    double sample_rate, centre_hz;
    float sync_snr;       /* sync pulse depth relative to its noise */
    float field_rate;     /* fields per second that reached the screen */
    float age_ms;         /* data age after decoding: average over a second */
    float age_max_ms;     /* ... and the largest */
    uint64_t banks;       /* banks received since opening */
    uint64_t banks_lost;  /* lost by the source */
    uint64_t demod_lost;  /* went stale before demodulation */
    uint64_t decode_lost; /* went stale before decoding */
    uint64_t fields;
    float snr_db;       /* carrier to noise in the channel, smoothed */
    float delay_ms;     /* from line capture to vrx_rows_shown: median over the last seconds */
    float delay_p99_ms; /* ... and the bound that 99 % of lines fit within */
    float draw_rate;    /* screen frames with new lines per second */
    float gain_db;      /* receiver gain, < 0: unknown */
    uint32_t restarts;  /* how many times the stream started over after a failure */
    uint32_t usb;       /* vrx_usb */
    float usb_done;     /* check progress, from 0 to 1 */
    float usb_loss;     /* fraction lost during the check, from 0 to 1 */
    uint32_t recording_iq; /* 1: recording of the received data is on */
    uint32_t scanning;     /* vrx_scan */
    uint32_t scan_steps;   /* how many steps were analyzed: when it changes, so does the map */
    uint32_t scan_passes;  /* passes completed since the scan started */
    uint32_t scan_checked; /* how many channels were already measured: 48 after the first pass, later if steps were lost in it */
    float scan_done;       /* progress of the current pass, from 0 to 1. Passes go one after another while the scan lasts */
    int32_t channel;       /* the receiver is on it or will return to it. -1: none yet, or a frequency outside the table */
    int32_t channel_keep;  /* the channel to open the source with next time, -1: none */
    uint32_t search;       /* 1: auto search is on */
    float search_in_s;     /* the next scan in this many seconds, < 0: the countdown is not running */
    uint32_t search_alive; /* 1: there was a picture before this scan */
    uint32_t search_empty; /* this many passes in a row found no transmitter */
    uint32_t weak;         /* weak reception: warning number, 0: none. A new number only after reception has been good */
    float usb_losing;      /* persistent losses over the last seconds: fraction lost, 0: unnoticeable */
    float cpu_losing;      /* the same, but because of a CPU shortage */
    uint32_t recording;    /* 1: video recording is on */
    float record_s;        /* recording length including the pre-record */
    uint32_t record_ready; /* 1: the pre-record has video, so recording can start even without a signal */
    uint32_t encoder;      /* vrx_encoder */
    uint64_t record_lost;  /* frames missing from the recording because the encoder or the disk could not keep up */
    uint64_t disk_free;    /* bytes free where the video folder is */
    float disk_left_s;     /* there is space for this many seconds of recording, < 0: unknown */
    uint32_t adapters;     /* how many adapters are connected. During reception only as of the last vrx_get_adapters */
    float scan_mhz;        /* below this frequency the current pass has already updated the map and the graph, above it the data is still old */
} vrx_state;

/* Why the picture stood still for a moment */
typedef enum vrx_cause {
    VRX_CAUSE_USB = 0,       /* the data came late or not at all */
    VRX_CAUSE_PROCESSOR = 1, /* demodulation or decoding did not keep up */
    VRX_CAUSE_RECEPTION = 2, /* the carrier faded */
    VRX_CAUSE_SCREEN = 3,    /* the lines were ready, but nobody drew them */
    VRX_CAUSE_UNKNOWN = 4
} vrx_cause;
#define VRX_CAUSES 5

/* How much of the processor is left */
typedef enum vrx_spare {
    VRX_SPARE_UNKNOWN = 0, /* there has been no picture for the last seconds */
    VRX_SPARE_NONE = 1,
    VRX_SPARE_LITTLE = 2,
    VRX_SPARE_PLENTY = 3
} vrx_spare;

/* A stutter: no new lines on the screen for over 45 ms, though the signal was not lost and nobody switched anything */
typedef struct vrx_smoothness {
    uint32_t size;
    uint32_t stutters[VRX_CAUSES]; /* since vrx_create, by vrx_cause */
    uint32_t recent[VRX_CAUSES];   /* ... in the last minute */
    uint32_t breaks;  /* how many times the signal was lost and came back, since vrx_create */
    uint32_t spare;   /* vrx_spare */
    float watched_s;  /* for how long there was a picture, since vrx_create */
    float last_s;     /* how long ago the last stutter was, < 0: there were none */
} vrx_smoothness;

typedef enum vrx_event_type {
    VRX_EVENT_STRONGER = 1,     /* auto search switched to channel: the signal there is stronger */
    VRX_EVENT_VIDEO_SAVED = 2,  /* path: a finished file, reason: why recording ended. A split recording: the last file */
    VRX_EVENT_VIDEO_FAILED = 3, /* nothing was recorded, reason */
    VRX_EVENT_SHOT_SAVED = 4,   /* path */
    VRX_EVENT_SHOT_FAILED = 5   /* the folder is unavailable or there is no space */
} vrx_event_type;

#define VRX_PATH 4096

/* A one-time event: unlike the state, it cannot be missed */
typedef struct vrx_event {
    uint32_t size;
    uint32_t type; /* vrx_event_type */
    int32_t channel;
    uint32_t reason;     /* vrx_stop */
    char path[VRX_PATH]; /* UTF-8; in a content:// folder, the file's address */
} vrx_event;

/* A map channel. Order: R1–R8, F, A, B, E, L. */
typedef struct vrx_channel {
    uint32_t size;
    char name[4];
    uint32_t mhz;
    uint32_t state; /* vrx_channel_state */
    float level_db; /* signal to noise in the channel, while there is something to measure */
    uint32_t idle;  /* 1: Wi-Fi that has not been heard here for 45 s */
} vrx_channel;

/* A signal on the spectrum */
typedef struct vrx_signal {
    uint32_t size;
    uint32_t kind;     /* VRX_CHANNEL_VIDEO, VRX_CHANNEL_DIGITAL or VRX_CHANNEL_WIFI */
    int32_t channel;   /* number of its channel in vrx_get_channels, -1: none */
    float mhz;         /* middle */
    float half_mhz;    /* half of the width */
    float level_db;
    uint32_t idle;     /* Wi-Fi: bit k: the k-th 20 MHz from the bottom have not been heard for 45 s */
} vrx_signal;

/* A connected adapter */
typedef struct vrx_adapter {
    uint32_t size;
    char id[64];     /* the socket it is plugged into: the adapter is recognized by it next time too */
    uint32_t bus;
    char port[24];   /* for display: "4", or "4.1" through a hub */
    uint32_t usb3;
    uint32_t used;   /* 1: the core works with it */
    uint32_t wanted; /* 1: it was selected by a command. id may have been extended, so save it from here */
} vrx_adapter;

/* Graph: level above noise from VRX_SPECTRUM_LOW_MHZ in steps of VRX_SPECTRUM_STEP_MHZ */
#define VRX_CHANNELS 48
#define VRX_SPECTRUM_POINTS 2481
#define VRX_SPECTRUM_LOW_MHZ 5340.0
#define VRX_SPECTRUM_STEP_MHZ 0.25

typedef struct vrx_rows {
    uint32_t size;
    uint32_t width, height; /* on input: the size dst was made for, on output: the frame size */
    uint32_t y0, y1;        /* lines [y0, y1) that have something new */
    double age_ms;          /* age of the newest of them */
    uint32_t old0, old1;    /* lines [old0, old1) among them have nothing new: when a field ends, the new ones are at both ends of the frame */
} vrx_rows;

typedef enum vrx_rows_result {
    VRX_ROWS_NONE = 0,   /* nothing new */
    VRX_ROWS_NEW = 1,    /* new lines copied */
    VRX_ROWS_RESIZED = 2 /* the size is different, nothing copied: prepare dst and call again */
} vrx_rows_result;

/* "Something new": a ready strip of lines (no more often than once every 2 ms) or the state changed. Called from core threads, must return at once and not call the core. */
typedef void (*vrx_notify)(void *user);

VRX_API const char *vrx_version(void);
VRX_API vrx_result vrx_create(const vrx_config *config, vrx_core **out);
/* Waits until the core threads stop. After this vrx_notify is not called. */
VRX_API void vrx_destroy(vrx_core *core);
/* Does not wait for execution: the command goes to the control thread. */
VRX_API vrx_result vrx_send(vrx_core *core, const vrx_command *command);
/* A snapshot of the state, always consistent. state->size must be filled in. */
VRX_API vrx_result vrx_get_state(vrx_core *core, vrx_state *state);
/* How smoothly the picture goes. size must be filled in. Only frames told about through vrx_rows_shown count. */
VRX_API vrx_result vrx_get_smoothness(vrx_core *core, vrx_smoothness *out);
/* The oldest unread event. 0: no events */
VRX_API uint32_t vrx_next_event(vrx_core *core, vrx_event *event);
/* The last scan. Return how many elements were written, up to n. The first element of the array must have size filled in:
 * it determines where the rest are. The channel table exists even without a scan. */
VRX_API uint32_t vrx_get_channels(vrx_core *core, vrx_channel *out, uint32_t n);
VRX_API uint32_t vrx_get_signals(vrx_core *core, vrx_signal *out, uint32_t n); /* from the strongest */
VRX_API uint32_t vrx_get_spectrum(vrx_core *core, float *db, uint32_t n);      /* dB, NaN: not measured yet */
/* Connected adapters, the order is stable. A call asks to refresh the list, so ask once a second while it is on screen. */
VRX_API uint32_t vrx_get_adapters(vrx_core *core, vrx_adapter *out, uint32_t n);
/* A line to the log, UTF-8. The filter strips personal data from it: MAC addresses, serial numbers, the user name. */
VRX_API void vrx_log(const char *text);
/* vrx_log does not wait for the disk. This does, but not longer than most_ms: call it where the process may end right after.
 * 0: the disk did not make it in time or refuses, or something was lost since this thread began to write after its last call */
VRX_API uint32_t vrx_log_flush(uint32_t most_ms);
/* The log as one file: about (versions, system), core metrics, the mode with all settings, the entries themselves. Replaces an
 * existing file. */
VRX_API vrx_result vrx_save_log(vrx_core *core, const char *path, const char *about);
/* Call before the first command. */
VRX_API void vrx_on_change(vrx_core *core, vrx_notify notify, void *user);
/* Lines newer than *seen (0 at first) into dst: RGBX, line y starts at dst + y * stride. A line the core is rewriting right
 * now is skipped until the next call, so for a new size fill dst with zeros first. After VRX_ROWS_NONE dst may hold a part of
 * the field that is being written: do not draw it. */
VRX_API vrx_rows_result vrx_read_rows(vrx_core *core, uint64_t *seen, void *dst, uint32_t stride, vrx_rows *rows);
/* A frame with all the lines already taken through vrx_read_rows has been handed to the screen. Needed only to measure latency
 * and to notice stutters. */
VRX_API void vrx_rows_shown(vrx_core *core);
/* The picture on the screen has got another size, or it was hidden and is back. If it stands for a moment, that is why, so it
 * does not count as a stutter. */
VRX_API void vrx_view_changed(vrx_core *core);
/* Priority of the current thread: 1 as for core threads, 0 normal. For the thread that draws: under CPU load a frame must
 * not wait for other work. */
VRX_API void vrx_thread_priority(uint32_t high);
/* Video correction: brightness, contrast, saturation from -1 to 1, 0 changes nothing. out: a 3×4 matrix by rows for RGB
 * from 0 to 1. The same for the screen, recording and screenshots. */
VRX_API void vrx_colour_matrix(float brightness, float contrast, float saturation, float out[12]);

#ifdef __cplusplus
}
#endif
#endif
