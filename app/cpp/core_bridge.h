// SPDX-License-Identifier: GPL-2.0-only
// The core for QML: commands, state and metrics. Frames do not come here, VideoItem takes them.
#pragma once
#include <QList>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>
#include <vector>

#include "render_wake.h"
#include "vrx/core.h"

struct Heard {  // a signal from the last scan
    uint32_t kind;
    int channel;  // channel number on the map, -1: none
    double mhz, half, db, top;  // top: the highest point on the graph
    uint32_t idle;              // as in vrx_signal
    struct Span {
        double from, to;  // MHz
        bool idle;        // a Wi-Fi network has been silent here for long: drawn dimmed
    };
    QList<Span> spans() const;
};

class CoreBridge : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Core)
    QML_SINGLETON
    // State: a change is visible at once
    // closed starting running restart noadapter driver access busy usb2 broken failed
    Q_PROPERTY(QString link READ link NOTIFY changed)
    Q_PROPERTY(int usb READ usb NOTIFY changed)  // vrx_usb: 0 not checked, 1 running, 2 good, 3 has losses, 4 unusable
    Q_PROPERTY(bool signal READ signal NOTIFY changed)
    Q_PROPERTY(QString standard READ standard NOTIFY changed)
    Q_PROPERTY(int frameWidth READ frameWidth NOTIFY changed)
    Q_PROPERTY(int frameHeight READ frameHeight NOTIFY changed)
    // Session: the core runs the channel and scanning
    Q_PROPERTY(int channel READ channel NOTIFY changed)          // -1: none yet
    Q_PROPERTY(int keep READ keep NOTIFY changed)                // open with it next time, -1: none
    Q_PROPERTY(QString scan READ scan NOTIFY changed)            // "" viewing, search, map
    Q_PROPERTY(bool search READ search NOTIFY changed)           // auto search is on
    Q_PROPERTY(bool searchAlive READ searchAlive NOTIFY changed)  // there was a picture before this scan
    Q_PROPERTY(int searchEmpty READ searchEmpty NOTIFY changed)  // this many passes found nobody
    Q_PROPERTY(int searchIn READ searchIn NOTIFY counted)        // s until the scan, -1: the countdown is not running
    Q_PROPERTY(int weak READ weak NOTIFY changed)                // number of the weak reception warning, 0: none
    Q_PROPERTY(bool usbLosing READ usbLosing NOTIFY changed)     // persistent losses
    Q_PROPERTY(bool cpuLosing READ cpuLosing NOTIFY changed)
    // Recording
    Q_PROPERTY(bool recording READ recording NOTIFY changed)
    Q_PROPERTY(bool recordReady READ recordReady NOTIFY changed)  // the pre-record has video
    Q_PROPERTY(QString encoder READ encoder NOTIFY changed)       // "": still being checked, or no recording
    Q_PROPERTY(int recordSeconds READ recordSeconds NOTIFY counted)  // including the pre-record
    // Metrics: 4 times a second
    Q_PROPERTY(double fieldRate READ fieldRate NOTIFY measured)  // fields per second
    Q_PROPERTY(double snr READ snr NOTIFY measured)              // dB
    Q_PROPERTY(double sampleRate READ sampleRate NOTIFY measured)  // MS/s
    Q_PROPERTY(double gain READ gain NOTIFY measured)            // dB, < 0: unknown
    Q_PROPERTY(int restarts READ restarts NOTIFY measured)
    Q_PROPERTY(double usbDone READ usbDone NOTIFY measured)      // check progress, from 0 to 1
    Q_PROPERTY(double delay READ delay NOTIFY measured)          // ms, median
    Q_PROPERTY(double delayWorst READ delayWorst NOTIFY measured)  // ms, 99 %
    Q_PROPERTY(double sourceLoss MEMBER source_loss_ NOTIFY measured)  // %, over the last second
    Q_PROPERTY(double cpuLoss MEMBER cpu_loss_ NOTIFY measured)
    Q_PROPERTY(double usbLosingShare READ usbLosingShare NOTIFY measured)  // %, while losses are persistent

    Q_PROPERTY(int recordLost READ recordLost NOTIFY measured)     // frames missing from the recording
    Q_PROPERTY(double diskFree READ diskFree NOTIFY measured)      // bytes, < 0: unknown
    Q_PROPERTY(double diskLeft READ diskLeft NOTIFY measured)      // there is enough for this many seconds of recording, < 0: unknown

    // Channel map and spectrum. A channel is a number everywhere here: 0..7 R1..R8, then F, A, B, E, L
    Q_PROPERTY(QStringList channelNames READ channelNames CONSTANT)
    Q_PROPERTY(QList<int> channelMhz READ channelMhz CONSTANT)
    Q_PROPERTY(QStringList kinds MEMBER kinds_ NOTIFY mapped)      // "" not checked, quiet video near digital dnear wifi idle (Wi-Fi silent for long)
    Q_PROPERTY(QList<int> levels MEMBER levels_ NOTIFY mapped)     // dB
    Q_PROPERTY(QVariantList found READ found NOTIFY mapped)        // signals from the strongest: kind, channel, mhz, half, db, top, spans
    Q_PROPERTY(int scanPasses READ scanPasses NOTIFY scanned)      // passes completed
    Q_PROPERTY(int scanChecked READ scanChecked NOTIFY scanned)    // channels already measured
    Q_PROPERTY(double scanDone MEMBER scan_done_ NOTIFY scanned)   // pass progress, from 0 to 1. Passes go one after another

    // Connected adapters: id, port, usb3, used, wanted. Refreshed while watchAdapters
    Q_PROPERTY(QVariantList adapters MEMBER adapters_ NOTIFY adaptersChanged)
    Q_PROPERTY(bool watchAdapters MEMBER watch_adapters_ NOTIFY watchChanged)
    // vrx_smoothness: stutters and recent (lists by vrx_cause), breaks, spare (vrx_spare), watched and ago (s). Refreshed while watchSmoothness
    Q_PROPERTY(QVariantMap smoothness MEMBER smoothness_ NOTIFY smoothnessChanged)
    Q_PROPERTY(bool watchSmoothness READ watchSmoothness WRITE setWatchSmoothness NOTIFY watchChanged)

public:
    explicit CoreBridge(QObject *parent = nullptr);
    ~CoreBridge() override { shutdown(); }
    void shutdown();  // stops the core. The window is already hidden by then

    QString link() const;
    int usb() const { return int(state_.usb); }
    bool signal() const { return state_.signal; }
    QString standard() const;
    int frameWidth() const { return int(state_.width); }
    int frameHeight() const { return int(state_.height); }
    double fieldRate() const { return state_.field_rate; }
    double snr() const { return state_.snr_db; }
    double sampleRate() const { return state_.sample_rate / 1e6; }
    double gain() const { return state_.gain_db; }
    int restarts() const { return int(state_.restarts); }
    double usbDone() const { return state_.usb_done; }
    double delay() const { return state_.delay_ms; }
    double delayWorst() const { return state_.delay_p99_ms; }

    int channel() const { return state_.channel; }
    int keep() const { return state_.source == VRX_SOURCE_ADAPTER ? state_.channel_keep : -1; }
    QString scan() const { return state_.scanning == VRX_SCAN_MAP ? QStringLiteral("map") : state_.scanning ? QStringLiteral("search") : QString(); }
    bool search() const { return state_.search; }
    bool searchAlive() const { return state_.search_alive; }
    int searchEmpty() const { return int(state_.search_empty); }
    int searchIn() const;
    int weak() const { return int(state_.weak); }
    // Without an adapter, banks are lost only by the CPU
    bool usbLosing() const { return state_.usb_losing > 0 && state_.source == VRX_SOURCE_ADAPTER; }
    bool cpuLosing() const { return state_.cpu_losing > 0 || (state_.usb_losing > 0 && state_.source != VRX_SOURCE_ADAPTER); }
    double usbLosingShare() const { return 100 * double(state_.usb_losing); }

    bool recording() const { return state_.recording; }
    bool recordReady() const { return state_.record_ready; }
    QString encoder() const;
    int recordSeconds() const { return int(state_.record_s); }
    int recordLost() const { return int(state_.record_lost); }
    double diskFree() const { return state_.disk_left_s < 0 ? -1 : double(state_.disk_free); }
    double diskLeft() const { return double(state_.disk_left_s); }

    Q_INVOKABLE void openAdapter(int channel);  // -1: no channel yet, the core searches by itself
    Q_INVOKABLE void close();
    Q_INVOKABLE void setRadio(const QVariantMap &radio);            // rate (vrx_rate), manualGain, gain (dB)
    Q_INVOKABLE void setChannel(int channel);                       // the user's choice
    Q_INVOKABLE void setSearch(bool on);
    Q_INVOKABLE void setInterval(int seconds);
    Q_INVOKABLE void checkUsb();
    Q_INVOKABLE void setAdapter(const QString &id);  // from the adapters list
    Q_INVOKABLE bool saveLog(const QString &path) const;
    Q_INVOKABLE void log(const QString &line) const;  // in English
    Q_INVOKABLE void setMap(bool open);  // scan while the map is open
    Q_INVOKABLE void setPicture(const QVariantMap &decoder);        // antenna, comb, smoothLines, holdTorn, autoLevels, denoise, carrier,
                                                                    // sparkle, wholeFields, for files: wide, brightness, contrast, saturation
    Q_INVOKABLE void setRecording(const QVariantMap &recording);    // kbps, before (s), video, shots (folders)
    Q_INVOKABLE void record(bool on);
    Q_INVOKABLE void shot();

    bool watchSmoothness() const { return watch_smoothness_; }
    void setWatchSmoothness(bool on);

    const QStringList &channelNames() const { return channel_names_; }
    const QList<int> &channelMhz() const { return channel_mhz_; }
    QVariantList found() const;
    int scanPasses() const { return scan_passes_; }
    int scanChecked() const { return scan_checked_; }
    const QList<float> &spectrum() const { return spectrum_; }
    const QList<Heard> &heard() const { return heard_; }

    vrx_core *core() const { return core_; }
    vrx_state read() const;
#ifdef VRX_DEV
    // Simulator: on, pal, muted, snr. Switching on takes effect from the next openAdapter
    Q_PROPERTY(QVariantMap simulator MEMBER simulator_ WRITE setSimulator NOTIFY simulatorChanged)
    void setSimulator(const QVariantMap &simulator);
    void pretend(const QString &link);  // show the state of an adapter that is not here now
    void pretendSmoothness(const QVariantMap &smoothness);  // show these numbers, the others are real
#endif

    RenderWake rows;  // there are new lines

signals:
    void changed();
    void counted();
    void measured();
    void stronger(int channel);  // auto search moved to where the signal is stronger
    void videoDone(const QString &path, int reason);  // vrx_stop. Empty path: nothing was recorded
    void shotDone(const QString &path);
    void mapped();
    void scanned();
    void adaptersChanged();
    void smoothnessChanged();
    void watchChanged();
#ifdef VRX_DEV
    void simulatorChanged();
#endif

private:
    vrx_command command(vrx_command_type type) const;
    void send(const vrx_command &command) { vrx_send(core_, &command); }
    void open(vrx_source source, int channel);
    void poll();
    void read_scan();
    void read_adapters();
    void read_smoothness();
    std::vector<vrx_channel> channels() const;

    vrx_core *core_ = nullptr;
    vrx_state state_{}, second_ago_{};
    vrx_picture picture_{};
    vrx_radio radio_{};
#ifdef VRX_DEV
    vrx_sim sim_{};
    QVariantMap simulator_;
    QString pretended_;
    QVariantMap pretended_smoothness_;
#endif
    double source_loss_ = 0, cpu_loss_ = 0;
    int polls_ = 0;
    QStringList channel_names_, kinds_;
    QList<int> channel_mhz_, levels_;
    QList<Heard> heard_;
    QList<float> spectrum_;
    bool map_ = false, watch_adapters_ = false, watch_smoothness_ = false;
    QVariantList adapters_;
    QVariantMap smoothness_;
    int scan_passes_ = 0, scan_checked_ = 0;
    double scan_done_ = 0;
    uint32_t scan_steps_ = 0;
    QTimer timer_;
};
