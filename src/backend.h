#pragma once

#include "filepicker.h"
#include "notifier.h"
#include "printerservice.h"

#include <QHash>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QUrl>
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
    Q_PROPERTY(QVariantList selectedCompletedJobs READ selectedCompletedJobs NOTIFY stateChanged)
    Q_PROPERTY(int selectedCompletedJobCount READ selectedCompletedJobCount NOTIFY stateChanged)
    Q_PROPERTY(int selectedJobIndex READ selectedJobIndex WRITE selectJobIndex NOTIFY jobSelectionChanged)
    Q_PROPERTY(QVariantList selectedPrimarySupplies READ selectedPrimarySupplies NOTIFY stateChanged)
    Q_PROPERTY(QVariantList selectedExtraSupplies READ selectedExtraSupplies NOTIFY stateChanged)
    Q_PROPERTY(QVariantMap selectedOptions READ selectedOptions NOTIFY stateChanged)
    Q_PROPERTY(QVariantMap selectedScanner READ selectedScanner NOTIFY stateChanged)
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
    Q_PROPERTY(QString pendingPrintFile READ pendingPrintFile NOTIFY pendingPrintFileChanged)
    Q_PROPERTY(bool pendingPrintIsImage READ pendingPrintIsImage NOTIFY pendingPrintFileChanged)
    Q_PROPERTY(bool confirmingTestPage READ confirmingTestPage NOTIFY confirmingTestPageChanged)
    Q_PROPERTY(bool scanRunning READ scanRunning NOTIFY scanStateChanged)
    Q_PROPERTY(QString scanProgressText READ scanProgressText NOTIFY scanStateChanged)
    Q_PROPERTY(QString lastScanPath READ lastScanPath NOTIFY scanStateChanged)
    Q_PROPERTY(QString lastScanFolder READ lastScanFolder NOTIFY scanStateChanged)
    Q_PROPERTY(bool lastScanIsImage READ lastScanIsImage NOTIFY scanStateChanged)
    Q_PROPERTY(bool notificationsEnabled READ notificationsEnabled WRITE setNotificationsEnabled NOTIFY settingsChanged)
    Q_PROPERTY(bool notifyJobNames READ notifyJobNames WRITE setNotifyJobNames NOTIFY settingsChanged)
    Q_PROPERTY(bool windowActive READ windowActive WRITE setWindowActive NOTIFY windowActiveChanged)

public:
    explicit Backend(PrinterService *service = nullptr, FilePicker *filePicker = nullptr, QObject *parent = nullptr);

    QVariantList items() const { return m_items; }
    int selectedIndex() const { return m_selectedIndex; }
    QVariantMap selectedItem() const;
    QVariantList selectedJobs() const { return m_selectedJobs; }
    int selectedJobCount() const { return m_selectedJobs.size(); }
    QVariantList selectedCompletedJobs() const { return m_selectedCompletedJobs; }
    int selectedCompletedJobCount() const { return m_selectedCompletedJobs.size(); }
    int selectedJobIndex() const { return m_selectedJobIndex; }
    QVariantList selectedPrimarySupplies() const { return m_selectedPrimarySupplies; }
    QVariantList selectedExtraSupplies() const { return m_selectedExtraSupplies; }
    QVariantMap selectedOptions() const { return m_selectedOptions; }
    QVariantMap selectedScanner() const { return m_selectedScanner; }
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
    QString pendingPrintFile() const { return m_pendingPrintFile; }
    bool pendingPrintIsImage() const;
    bool confirmingTestPage() const { return m_confirmingTestPage; }
    bool scanRunning() const { return m_scanRunning; }
    QString scanProgressText() const { return m_scanProgressText; }
    QString lastScanPath() const { return m_lastScanPath; }
    QString lastScanFolder() const { return m_lastScanFolder; }
    bool lastScanIsImage() const;
    bool notificationsEnabled() const { return m_notifier.enabled(); }
    bool notifyJobNames() const { return m_notifier.notifyJobNames(); }
    bool windowActive() const { return m_windowActive; }

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void selectIndex(int index);
    Q_INVOKABLE void selectPrevious();
    Q_INVOKABLE void selectNext();
    Q_INVOKABLE void selectJobIndex(int index);
    Q_INVOKABLE void cancelSelectedJob();
    Q_INVOKABLE void loadDrivers(bool force = false);
    Q_INVOKABLE void scanDevices();
    Q_INVOKABLE void setDriverFilter(const QString &filter);
    Q_INVOKABLE void setDriverHint(const QString &hint);
    Q_INVOKABLE void choosePpdFile(QWindow *parentWindow);
    Q_INVOKABLE void clearPickedPpd();
    Q_INVOKABLE void choosePrintFile(QWindow *parentWindow);
    Q_INVOKABLE void setPendingPrintFile(const QString &path);
    Q_INVOKABLE void acceptDroppedUrls(const QList<QUrl> &urls, int targetPrinterIndex = -1);
    Q_INVOKABLE void clearPendingPrintFile();
    Q_INVOKABLE void clearStatus();
    Q_INVOKABLE QString sanitizeName(const QString &raw) const;

    Q_INVOKABLE void addPrinter(const QString &name, const QString &uri, const QString &driverPpd,
                                const QString &localPpdPath, const QString &description, bool makeDefault);
    Q_INVOKABLE void removeSelectedPrinter();
    Q_INVOKABLE void setSelectedAsDefault();
    Q_INVOKABLE void toggleSelectedEnabled();
    Q_INVOKABLE void requestTestPageForSelected();
    Q_INVOKABLE void resetTestPageConfirm();
    Q_INVOKABLE void printTestPageForSelected();
    Q_INVOKABLE void printColorTestPageForSelected();
    Q_INVOKABLE void printPendingFile(int copies, const QString &colorMode, const QString &duplex,
                                      const QString &paperSize, const QString &pageRange);
    Q_INVOKABLE void cancelJob(const QString &jobId);
    Q_INVOKABLE void cancelAllJobsForSelected();
    Q_INVOKABLE void holdJob(const QString &jobId);
    Q_INVOKABLE void releaseJob(const QString &jobId);
    Q_INVOKABLE void reprintJob(const QString &jobId);
    Q_INVOKABLE void saveSelectedOptions(const QString &colorMode, const QString &duplex, const QString &paperSize,
                                         const QString &quality);
    Q_INVOKABLE void setSelectedSnmpHost(const QString &host);
    Q_INVOKABLE void openSelectedWebPage();
    Q_INVOKABLE void startScanForSelected(const QString &source, const QString &colorMode, int dpi,
                                          const QString &pageSize, const QString &format, bool openAfter);
    Q_INVOKABLE void cancelActiveScan();
    Q_INVOKABLE void openLocalPath(const QString &path);

    void setNotificationsEnabled(bool enabled);
    void setNotifyJobNames(bool include);
    void setWindowActive(bool active);
    void retranslate();

signals:
    void stateChanged();
    void selectionChanged();
    void jobSelectionChanged();
    void busyChanged();
    void scanningChanged();
    void statusChanged();
    void driversChanged();
    void pickedPpdChanged();
    void pendingPrintFileChanged();
    void confirmingTestPageChanged();
    void scanStateChanged();
    void settingsChanged();
    void windowActiveChanged();
    void printerAdded(const QString &name);
    void quickPrintRequested();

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
        SendingColorTestPage,
        ColorTestPageSent,
        SendingPrintFile,
        PrintFileSent,
        CancellingJob,
        JobCancelled,
        CancellingAllJobs,
        AllJobsCancelled,
        UpdatingJob,
        JobHeld,
        JobResumed,
        JobReprinted,
        SavingOptions,
        OptionsSaved,
        SnmpHostUpdated,
        ScanDone,
        DocumentScanned,
        ScanCancelled,
        RawError
    };

    void applySnapshot(const Snapshot &snap, const QString &preferId);
    void processSnapshotNotifications(const Snapshot &snap);
    void rebuildItems(const QString &preferId = {});
    void rebuildSelectedDetails();
    void rebuildFilteredDrivers();
    void setBusy(bool busy);
    void setStatus(StatusKind kind, const QString &arg = {}, bool isError = false);

    PrinterService *m_service = nullptr;
    FilePicker *m_filePicker = nullptr;
    Notifier m_notifier;

    bool m_cupsAvailable = true;
    QString m_cupsError;
    QList<PrinterInfo> m_printers;
    QList<DetectedDevice> m_detected;
    QList<PrintJob> m_jobs;
    QList<PrintJob> m_completedJobs;
    QList<DriverInfo> m_allDrivers;

    // Previous state snapshots for change-driven desktop notifications.
    bool m_hasBaselineSnapshot = false;
    QHash<QString, PrintJob> m_prevActiveJobs;
    QHash<QString, QString> m_prevPrinterAlerts;

    QVariantList m_items;
    QVariantList m_selectedJobs;
    QVariantList m_selectedCompletedJobs;
    QVariantList m_selectedPrimarySupplies;
    QVariantList m_selectedExtraSupplies;
    QVariantMap m_selectedOptions;
    QVariantMap m_selectedScanner;
    QVariantList m_detectedList;
    QVariantList m_filteredDrivers;

    int m_selectedIndex = -1;
    int m_selectedJobIndex = -1;
    bool m_busy = false;
    bool m_scanning = false;
    bool m_driversLoaded = false;
    bool m_loadingDrivers = false;
    bool m_confirmingTestPage = false;
    QTimer m_testConfirmTimer;
    QTimer m_activeRefreshTimer;
    bool m_windowActive = false;

    bool m_scanRunning = false;
    QString m_scanProgressText;
    QString m_lastScanPath;
    QString m_lastScanFolder;

    StatusKind m_statusKind = StatusKind::None;
    QString m_statusArg;
    bool m_statusIsError = false;

    QString m_driverFilter;
    QString m_driverHint;
    QString m_pickedPpdPath;
    QString m_pendingPrintFile;
};
