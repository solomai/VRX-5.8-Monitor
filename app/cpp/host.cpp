// SPDX-License-Identifier: GPL-2.0-only
#include "host.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHash>
#include <QKeyEvent>
#include <QLocale>
#include <QScreen>
#include <QSettings>
#include <algorithm>

#ifdef Q_OS_ANDROID
#include "platform/folders.h"
#endif
#include "platform/system.h"

// Computed once: if the place depended on the width, the window would shift when dragged by its edge
static QRect start_place() {
    const QScreen *const screen = QGuiApplication::primaryScreen();
    if (!screen) return {QPoint(0, 0), Host::options.size};
    if (Host::options.aside) return {screen->geometry().bottomRight(), Host::options.size};
    constexpr int kTitle = 32, kGap = 8;
    const QRect free = screen->availableGeometry().adjusted(kGap, kTitle + kGap, -kGap, -kGap);
    const QSize size = Host::options.quiet || Host::options.mobile ? Host::options.size : Host::options.size.boundedTo(free.size());
    return {QPoint(std::max(free.left(), free.center().x() - size.width() / 2), std::max(free.top(), free.center().y() - size.height() / 2)), size};
}

Host::Host(QQmlEngine *engine) : engine_(engine), start_(start_place()) {
    load(options.language);
#ifdef Q_OS_MACOS
    QCoreApplication::instance()->installEventFilter(this);
#endif
}

void Host::load(const QString &language) {
    language_ = language;
    QCoreApplication::removeTranslator(&translator_);
    if (translator_.load(dictionary(language))) QCoreApplication::installTranslator(&translator_);
}

QVariantList Host::languages() {
    // Each dictionary says itself what its language is called. English first, the rest alphabetically, Č next to C
    static constexpr struct { const char *text, *comment; } kName = QT_TRANSLATE_NOOP3("Host", "English", "Name of the language of this file, written in that language");
    QVariantList all;
    for (const QFileInfo &file : QDir(":/i18n").entryInfoList({"vrx_*.qm"})) {
        const QString code = file.completeBaseName().mid(4);
        QTranslator own;
        QString name = own.load(file.filePath()) ? own.translate("Host", kName.text, kName.comment) : QString();
        if (name.isEmpty()) name = QLocale(code).nativeLanguageName();
        all += QVariantMap{{"code", code}, {"name", name}};
    }
    std::ranges::sort(all, [](const QVariant &a, const QVariant &b) {
        const auto key = [](const QVariant &v) { return std::pair(v.toMap()["code"].toString() != "en", v.toMap()["name"].toString().normalized(QString::NormalizationForm_D)); };
        return key(a) < key(b);
    });
    return all;
}

// The system's interface language if there is a dictionary for it, otherwise English. The Windows installer chooses the
// same way. QLocale::system().language() does not fit: on Windows it is the date and number format, and that may come
// from another language
QString Host::systemLanguage() {
    QString code = QLocale::system().uiLanguages().value(0).replace('-', '_');
    while (!code.isEmpty() && !QFile::exists(dictionary(code))) code.truncate(std::max(code.lastIndexOf('_'), qsizetype(0)));  // uk_UA, then uk
    return code.isEmpty() ? QStringLiteral("en") : code;
}

void Host::setLanguage(const QString &language) {
    if (language == language_) return;
    load(language);
    QSettings(options.settings, QSettings::IniFormat).setValue("language", language);
    emit languageChanged();
    engine_->retranslate();
}

#ifdef Q_OS_WIN
static const QHash<quint32, QString> kKeys{{0x1E, "A"}, {0x21, "F"}, {0x22, "G"}, {0x17, "I"}, {0x2E, "C"}, {0x13, "R"}, {0x1F, "S"}};
#elif defined(Q_OS_MACOS)
static const QHash<quint32, QString> kKeys{{0, "A"}, {3, "F"}, {5, "G"}, {34, "I"}, {8, "C"}, {15, "R"}, {1, "S"}};
#else
static const QHash<quint32, QString> kKeys{{38, "A"}, {41, "F"}, {42, "G"}, {31, "I"}, {54, "C"}, {27, "R"}, {39, "S"}};
#endif
#ifdef Q_OS_MACOS
bool Host::eventFilter(QObject *, QEvent *event) {
    if (event->type() == QEvent::KeyPress) pressed_ = static_cast<QKeyEvent *>(event)->nativeVirtualKey();
    return false;
}
QString Host::letter(quint32) const { return kKeys.value(pressed_); }
quint32 Host::scanCode(const QString &letter) { return kKeys.key(letter, 0xFFFF); }  // 0 is the letter A there
#else
QString Host::letter(quint32 scan_code) const { return kKeys.value(scan_code); }
quint32 Host::scanCode(const QString &letter) { return kKeys.key(letter); }
#endif

bool Host::sound() const { return vrx::app::can_beep(); }
void Host::keepAwake(bool on) { vrx::app::keep_awake(on); }
void Host::beep() { vrx::app::beep(); }
void Host::showFile(const QString &path) { vrx::app::show_file(path); }
void Host::shareLog() { vrx::app::share_file(options.shared); }

#ifdef Q_OS_ANDROID
bool Host::folders() {
    static const bool can = vrx::app::can_pick_folder();
    return can;
}
void Host::pickFolder(const QString &now) { vrx::app::pick_folder(now, this, [this](const QString &folder) { emit folderPicked(folder); }); }
QString Host::folderName(const QString &path) const { return path.startsWith("content:") ? vrx::app::folder_name(path) : path; }
#else
bool Host::folders() { return true; }
void Host::pickFolder(const QString &) {}
QString Host::folderName(const QString &path) const { return path; }
#endif
