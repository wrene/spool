#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <functional>

struct PrinterInfo {
    QString name;
    QString uri;
    QString model;
    QString state; // "idle", "printing", "paused"
    QString stateMessage;
    bool isDefault = false;
    bool enabled = true;
};

struct DetectedDevice {
    QString uri;
    QString displayName;
    QString manufacturer;
    QString product;
    QString serial;
    QString transport; // "usb" or "network"
    QString suggestedName;
};

struct DriverInfo {
    QString ppd;
    QString description;
};

struct PrintJob {
    QString id;
    QString printer;
    QString owner;
    qint64 sizeBytes = 0;
    QString submitted;
};

struct Snapshot {
    bool cupsAvailable = true;
    QString cupsError;
    QList<PrinterInfo> printers;
    QList<DetectedDevice> detectedDevices;
    QList<PrintJob> jobs;
};

// Asynchronous interface to CUPS and USB printer discovery. Kept abstract so
// unit tests and the UI test suite can inject an in-memory fake service.
class PrinterService : public QObject {
    Q_OBJECT

public:
    using ActionCallback = std::function<void(bool ok, const QString &error)>;
    using SnapshotCallback = std::function<void(const Snapshot &snapshot)>;
    using DriversCallback = std::function<void(bool ok, const QList<DriverInfo> &drivers, const QString &error)>;
    using DevicesCallback = std::function<void(bool ok, const QList<DetectedDevice> &devices, const QString &error)>;

    explicit PrinterService(QObject *parent = nullptr) : QObject(parent) {}
    ~PrinterService() override = default;

    virtual void fetchSnapshot(SnapshotCallback callback) = 0;
    virtual void fetchDrivers(DriversCallback callback) = 0;
    virtual void scanNetworkAndCupsDevices(DevicesCallback callback) = 0;

    virtual void addPrinter(const QString &name, const QString &uri, const QString &driverPpd,
                            const QString &localPpdPath, const QString &description, bool makeDefault,
                            ActionCallback callback) = 0;
    virtual void removePrinter(const QString &name, ActionCallback callback) = 0;
    virtual void setDefaultPrinter(const QString &name, ActionCallback callback) = 0;
    virtual void setPrinterEnabled(const QString &name, bool enabled, ActionCallback callback) = 0;
    virtual void printTestPage(const QString &name, ActionCallback callback) = 0;
    virtual void cancelJob(const QString &jobId, ActionCallback callback) = 0;

signals:
    void hardwareChanged();
};

// Production service talking to CUPS CLI tools (with LC_ALL=C), sysfs USB
// printer interfaces, and org.opensuse.CupsPkHelper.Mechanism over System D-Bus
// (falling back to pkexec lpadmin when the helper is unavailable).
class CupsPrinterService : public PrinterService {
    Q_OBJECT

public:
    explicit CupsPrinterService(QObject *parent = nullptr, const QString &sysfsUsbPath = QStringLiteral("/sys/bus/usb/devices"),
                                const QString &ppdDir = QStringLiteral("/etc/cups/ppd"),
                                const QString &usbDevDir = QStringLiteral("/dev/usb"));
    ~CupsPrinterService() override;

    void fetchSnapshot(SnapshotCallback callback) override;
    void fetchDrivers(DriversCallback callback) override;
    void scanNetworkAndCupsDevices(DevicesCallback callback) override;

    void addPrinter(const QString &name, const QString &uri, const QString &driverPpd,
                    const QString &localPpdPath, const QString &description, bool makeDefault,
                    ActionCallback callback) override;
    void removePrinter(const QString &name, ActionCallback callback) override;
    void setDefaultPrinter(const QString &name, ActionCallback callback) override;
    void setPrinterEnabled(const QString &name, bool enabled, ActionCallback callback) override;
    void printTestPage(const QString &name, ActionCallback callback) override;
    void cancelJob(const QString &jobId, ActionCallback callback) override;

    // Pure parsing helpers exposed for deterministic unit tests.
    static QList<PrinterInfo> parseLpstatStatus(const QString &output, const QString &ppdDir = {});
    static QList<PrintJob> parseLpstatJobs(const QString &output);
    static QList<DriverInfo> parseLpinfoDrivers(const QString &output);
    static QList<DetectedDevice> parseDriverlessOutput(const QString &output);
    static QList<DetectedDevice> scanUsbPrinters(const QString &sysfsUsbPath);
    static QString readPpdNickName(const QString &ppdPath);
    static QString parseLpoptionsModel(const QString &output);
    static QString buildUsbUri(const QString &manufacturer, const QString &product, const QString &serial);
    static QString sanitizeQueueName(const QString &raw);
    static QList<DriverInfo> rankDrivers(const QList<DriverInfo> &drivers, const QString &deviceHint,
                                         const QString &filterText);

private:
    void setupWatchers();
    void callCupsPkHelper(const QString &method, const QVariantList &args,
                          std::function<void(bool serviceAvailable, bool ok, const QString &error)> callback);
    void runPkexecLpadmin(const QStringList &args, ActionCallback callback);

    QString m_sysfsUsbPath;
    QString m_ppdDir;
    QString m_usbDevDir;
};

// Demo service populated with clean, personal-data-free printers for screenshots
// and offline exploration (activated only when SPOOL_DEMO=1).
class DemoPrinterService : public PrinterService {
    Q_OBJECT

public:
    explicit DemoPrinterService(QObject *parent = nullptr);

    void fetchSnapshot(SnapshotCallback callback) override;
    void fetchDrivers(DriversCallback callback) override;
    void scanNetworkAndCupsDevices(DevicesCallback callback) override;
    void addPrinter(const QString &name, const QString &uri, const QString &driverPpd,
                    const QString &localPpdPath, const QString &description, bool makeDefault,
                    ActionCallback callback) override;
    void removePrinter(const QString &name, ActionCallback callback) override;
    void setDefaultPrinter(const QString &name, ActionCallback callback) override;
    void setPrinterEnabled(const QString &name, bool enabled, ActionCallback callback) override;
    void printTestPage(const QString &name, ActionCallback callback) override;
    void cancelJob(const QString &jobId, ActionCallback callback) override;

private:
    QList<PrinterInfo> m_printers;
    QList<DetectedDevice> m_detected;
    QList<PrintJob> m_jobs;
    QList<DriverInfo> m_drivers;
    int m_nextJob = 42;
};
