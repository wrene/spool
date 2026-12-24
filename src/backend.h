#pragma once

#include "filepicker.h"
#include "printerservice.h"

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

class QWindow;

class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList items READ items NOTIFY stateChanged)
    Q_PROPERTY(int selectedIndex READ selectedIndex WRITE selectIndex NOTIFY selectionChanged)
    Q_PROPERTY(QVariantMap selectedItem READ selectedItem NOTIFY selectionChanged)
    Q_PROPERTY(QVariantList selectedJobs READ selectedJobs NOTIFY stateChanged)
    Q_PROPERTY(int selectedJobCount READ selectedJobCount NOTIFY stateChanged)
    Q_PROPERTY(bool cupsAvailable READ cupsAvailable NOTIFY stateChanged)
    Q_PROPERTY(QString cupsError READ cupsError NOTIFY stateChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(bool scanning READ scanning NOTIFY scanningChanged)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusChanged)
    Q_PROPERTY(bool statusIsError READ statusIsError NOTIFY statusChanged)
    Q_PROPERTY(QVariantList drivers READ drivers NOTIFY driversChanged)
    Q_PROPERTY(bool loadingDrivers READ loadingDrivers NOTIFY driversChanged)
    Q_PROPERTY(QString driverFilter READ driverFilter WRITE setDriverFilter NOTIFY driversChanged)
    Q_PROPERTY(QString driverHint READ driverHint WRITE setDriverHint NOTIFY driversChanged)
    Q_PROPERTY(QVariantList detectedDevices READ detectedDevices NOTIFY stateChanged)
    Q_PROPERTY(QString pickedPpdPath READ pickedPpdPath NOTIFY pickedPpdChanged)

public:
    explicit Backend(PrinterService *service = nullptr, FilePicker *filePicker = nullptr, QObject *parent = nullptr);

    QVariantList items() const { return m_items; }
    int selectedIndex() const { return m_selectedIndex; }
    QVariantMap selectedItem() const;
    QVariantList selectedJobs() const { return m_selectedJobs; }
    int selectedJobCount() const { return m_selectedJobs.size(); }
    bool cupsAvailable() const { return m_cupsAvailable; }
    QString cupsError() const { return m_cupsError; }
    bool busy() const { return m_busy; }
    bool scanning() const { return m_scanning; }
    QString statusMessage() const;
    bool statusIsError() const { return m_statusIsError; }
    QVariantList drivers() const { return m_filteredDrivers; }
    bool loadingDrivers() const { return m_loadingDrivers; }
    QString driverFilter() const { return m_driverFilter; }
    QString driverHint() const { return m_driverHint; }
    QVariantList detectedDevices() const { return m_detectedList; }
    QString pickedPpdPath() const { return m_pickedPpdPath; }

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void selectIndex(int index);
    Q_INVOKABLE void selectPrevious();
    Q_INVOKABLE void selectNext();
    Q_INVOKABLE void loadDrivers(bool force = false);
    Q_INVOKABLE void scanDevices();
    Q_INVOKABLE void setDriverFilter(const QString &filter);
    Q_INVOKABLE void setDriverHint(const QString &hint);
    Q_INVOKABLE void choosePpdFile(QWindow *parentWindow);
    Q_INVOKABLE void clearPickedPpd();
    Q_INVOKABLE void clearStatus();
    Q_INVOKABLE QString sanitizeName(const QString &raw) const;

    Q_INVOKABLE void addPrinter(const QString &name, const QString &uri, const QString &driverPpd,
                                const QString &localPpdPath, const QString &description, bool makeDefault);
    Q_INVOKABLE void removeSelectedPrinter();
    Q_INVOKABLE void setSelectedAsDefault();
    Q_INVOKABLE void toggleSelectedEnabled();
    Q_INVOKABLE void printTestPageForSelected();
    Q_INVOKABLE void cancelJob(const QString &jobId);

    void retranslate();

signals:
    void stateChanged();
    void selectionChanged();
    void busyChanged();
    void scanningChanged();
    void statusChanged();
    void driversChanged();
    void pickedPpdChanged();
    void printerAdded(const QString &name);

private:
    enum class StatusKind {
        None,
        AddingPrinter,
        PrinterAdded,
        RemovingPrinter,
        PrinterRemoved,
        SettingDefault,
        DefaultUpdated,
        TogglingPause,
        PrinterPaused,
        PrinterResumed,
        SendingTestPage,
        TestPageSent,
        CancellingJob,
        JobCancelled,
        ScanDone,
        RawError
    };

    void rebuildItems(const QString &preferId = {});
    void rebuildSelectedJobs();
    void rebuildFilteredDrivers();
    void setBusy(bool busy);
    void setStatus(StatusKind kind, const QString &arg = {}, bool isError = false);

    PrinterService *m_service = nullptr;
    FilePicker *m_filePicker = nullptr;

    bool m_cupsAvailable = true;
    QString m_cupsError;
    QList<PrinterInfo> m_printers;
    QList<DetectedDevice> m_detected;
    QList<PrintJob> m_jobs;
    QList<DriverInfo> m_allDrivers;

    QVariantList m_items;
    QVariantList m_selectedJobs;
    QVariantList m_detectedList;
    QVariantList m_filteredDrivers;

    int m_selectedIndex = -1;
    bool m_busy = false;
    bool m_scanning = false;
    bool m_driversLoaded = false;
    bool m_loadingDrivers = false;

    StatusKind m_statusKind = StatusKind::None;
    QString m_statusArg;
    bool m_statusIsError = false;

    QString m_driverFilter;
    QString m_driverHint;
    QString m_pickedPpdPath;
};
