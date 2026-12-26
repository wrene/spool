#pragma once

#include "filepicker.h"

#include <QDBusServiceWatcher>
#include <QString>
#include <QTimer>

// Native file picker backed by xdg-desktop-portal (org.freedesktop.portal.FileChooser)
// over the session D-Bus. Survives a portal that stops answering or vanishes
// mid-dialog, following Omacut's PortalFilePicker pattern.
class PortalFilePicker : public FilePicker {
    Q_OBJECT

public:
    explicit PortalFilePicker(QObject *parent = nullptr);
    ~PortalFilePicker() override;

    void openPpdFile(QWindow *parentWindow, const QString &title) override;
    void openPrintFile(QWindow *parentWindow, const QString &title) override;

private slots:
    void handleResponse(uint response, const QVariantMap &results);

private:
    enum class Mode { Ppd, PrintFile };
    void openWithMode(Mode mode, const QString &title);
    void finishRequest();

    Mode m_mode = Mode::Ppd;
    QString m_requestPath;
    QDBusServiceWatcher m_portalWatcher;
    QTimer m_callTimeout;
};
