#pragma once

#include <QObject>
#include <QString>

class QWindow;

// Abstract file picker for choosing a local PPD driver or printable file; the
// production implementation uses xdg-desktop-portal over D-Bus, and tests
// inject a fake.
class FilePicker : public QObject {
    Q_OBJECT

public:
    explicit FilePicker(QObject *parent = nullptr) : QObject(parent) {}
    ~FilePicker() override = default;

    virtual void openPpdFile(QWindow *parentWindow, const QString &title) = 0;
    virtual void openPrintFile(QWindow *parentWindow, const QString &title) = 0;

signals:
    void filePicked(const QString &path);
    void printFilePicked(const QString &path);
    void cancelled();
    void failed(const QString &message);
};
