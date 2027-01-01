// SPDX-License-Identifier: GPL-2.0-only
// The QML bridge to the system: language, physical keys, the smartphone look
#pragma once
#include <QObject>
#include <QQmlEngine>
#include <QRect>
#include <QSize>
#include <QTranslator>
#include <QUrl>
#include <QVariantList>

// The dictionary of the window. The log is in English in any language, and the texts of the messages have to be there only
// once: for the log they are asked for again, with the dictionary silent, and then qsTr() gives the text from the source
class Words : public QTranslator {
public:
    bool silent = false;
    QString translate(const char *context, const char *text, const char *comment, int n) const override {
        return silent ? QString() : QTranslator::translate(context, text, comment, n);
    }
};

struct HostOptions {
    QString language;     // dictionary code: en, uk, de
    QString settings;     // settings file
    QString videos, shots;  // folders until the user picks their own
    QString documents;      // where to offer saving the log
    QString log;            // log folder, empty: no log
    QString shared;         // Android: the file in which the log is given to another program
    QSize size{1280, 800};
    bool mobile = false;
#ifdef VRX_DEV
    bool simulator = false;  // start with the simulator instead of the adapter
#endif
    bool aside = false;   // screenshot: the window beyond the screen edge
    bool quiet = false;   // check: do not take focus
};

class Host : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(bool mobile READ mobile CONSTANT)
    Q_PROPERTY(QUrl devPanel READ devPanel CONSTANT)  // development settings, empty in a release
    Q_PROPERTY(bool sound READ sound CONSTANT)      // whether the system can play a beep
    Q_PROPERTY(bool folders READ folders CONSTANT)  // whether the system lets you choose where to save
    Q_PROPERTY(bool dialogs READ dialogs CONSTANT)  // whether Qt file dialogs exist. On Android a folder is picked in a system window: pickFolder
    Q_PROPERTY(QString videos READ videos CONSTANT)
    Q_PROPERTY(QString shots READ shots CONSTANT)
    Q_PROPERTY(QString documents READ documents CONSTANT)
    Q_PROPERTY(QString shared READ shared CONSTANT)
    Q_PROPERTY(QUrl settings READ settings CONSTANT)
    Q_PROPERTY(bool aside READ aside CONSTANT)
    Q_PROPERTY(bool quiet READ quiet CONSTANT)
    Q_PROPERTY(QSize startSize READ startSize CONSTANT)
    Q_PROPERTY(QRect start READ start CONSTANT)  // where to open the window: in the middle, but not larger than the screen
    Q_PROPERTY(QString language READ language WRITE setLanguage NOTIFY languageChanged)
    Q_PROPERTY(QVariantList languages READ languages CONSTANT)  // all available dictionaries: code, name

public:
    static inline HostOptions options;

    static Host *create(QQmlEngine *engine, QJSEngine *) { return new Host(engine); }
    explicit Host(QQmlEngine *engine);

    bool mobile() const { return options.mobile; }
#ifdef VRX_DEV
    QUrl devPanel() const { return QUrl("qrc:/qt/qml/Vrx/dev/SimulatorPanel.qml"); }
#else
    QUrl devPanel() const { return {}; }
#endif
#ifdef Q_OS_ANDROID
    static constexpr bool dialogs() { return false; }
#else
    static constexpr bool dialogs() { return true; }
#endif
    static bool folders();
    bool sound() const;
    QUrl settings() const { return QUrl::fromLocalFile(options.settings); }
    QString videos() const { return options.videos; }
    QString shots() const { return options.shots; }
    QString documents() const { return options.documents; }
    QString shared() const { return options.shared; }
    bool aside() const { return options.aside; }
    bool quiet() const { return options.quiet; }
    QSize startSize() const { return options.size; }
    QRect start() const { return start_; }
    QString language() const { return language_; }
    void setLanguage(const QString &language);
    static QVariantList languages();
    static QString systemLanguage();
    static QString dictionary(const QString &language) { return ":/i18n/vrx_" + language + ".qm"; }

    Q_INVOKABLE void plain(bool on) { translator_.silent = on; }  // qsTr() gives English. Only for the length of one call: Store.english()

    // A letter by the key's position, not by the layout
    Q_INVOKABLE QString letter(quint32 scan_code) const;
    static quint32 scanCode(const QString &letter);
#ifdef Q_OS_MACOS  // there the position is in nativeVirtualKey, and QML does not see that field: we remember it on the way
    bool eventFilter(QObject *, QEvent *event) override;
    quint32 pressed_ = 0;
#endif
    Q_INVOKABLE void keepAwake(bool on);  // do not turn off the screen
    Q_INVOKABLE void beep();
    Q_INVOKABLE void showFile(const QString &path);  // the folder with the file selected or, on Android, the file itself
    Q_INVOKABLE void shareLog();  // Android: the log is already saved in options.shared
    Q_INVOKABLE void pickFolder(const QString &now);  // Android: the answer in folderPicked, if a folder was picked
    Q_INVOKABLE QString folderName(const QString &path) const;  // how to show it: on Android there may be a content:// address instead of a path
    Q_INVOKABLE QString path(const QUrl &folder) const { return folder.toLocalFile(); }
    Q_INVOKABLE QUrl url(const QString &path) const { return QUrl::fromLocalFile(path); }

signals:
    void languageChanged();
    void folderPicked(const QString &path);

private:
    void load(const QString &language);

    QQmlEngine *engine_;
    Words translator_;
    QRect start_;
    QString language_;
};
