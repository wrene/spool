#pragma once

#include "esclscanner.h"

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <functional>

struct TonerSupply {
    QString name;
    QString colorHex; // e.g. "#00BCD4"
    int level = -1;   // 0..100, -1 if unknown
    QString type = QStringLiteral("toner"); // "toner", "ink", "drum", "fuser", "waste", "other"
    bool isLow = false;
};

struct PrinterOptions {
    QString colorMode = QStringLiteral("color"); // "color" or "mono"
    QString duplex = QStringLiteral("none");     // "none", "long-edge", "short-edge"
    QString paperSize = QStringLiteral("A4");    // "A4", "Letter", "Legal", ...
    QString quality = QStringLiteral("normal");  // "draft", "normal", "high"
    QStringList supportedPaperSizes{QStringLiteral("A4"), QStringLiteral("Letter"), QStringLiteral("Legal")};
    bool supportsColor = true;
    bool supportsDuplex = false;
};

struct PrinterInfo {
    QString name;        // Raw CUPS queue ID (e.g. "Dell_C1660w_Color_Printer")
    QString displayName; // Clean human-readable name without underscores
    QString uri;
    QString snmpHost;    // Optional Wi-Fi/LAN IP or hostname for SNMP toner & EWS on USB printers
    QString model;
    QString state; // "idle", "printing", "paused", "sleeping", "offline", "error"
    QString stateMessage;
    QString stateReason; // human-readable alert reason (e.g. "Out of paper", "Paper jam")
    bool hasAlert = false;
    bool isDefault = false;
    bool enabled = true;
    QString loadedPaper; // e.g. "A4", "Letter"
    QString webUrl;      // Embedded Web Server or CUPS printer page
    QList<TonerSupply> supplies;
    QDateTime suppliesUpdated;
    PrinterOptions options;
    EsclScannerEndpoint scanner;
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
    QString title; // Human-readable document title
    QString owner;
    qint64 sizeBytes = 0;
    QString submitted;
    QString state = QStringLiteral("waiting"); // "printing", "waiting", "held", "completed", "cancelled", "aborted"
    int pagesCompleted = 0;
    int totalPages = 0;
    bool completed = false;
    QString fileType = QStringLiteral("doc"); // "pdf", "image", "text", "doc"
};

struct PrintFileRequest {
    QString printerName;
    QString filePath;
    int copies = 1;
    QString colorMode = QStringLiteral("color"); // "color", "mono"
    QString duplex = QStringLiteral("none");     // "none", "long-edge", "short-edge"
    QString paperSize = QStringLiteral("A4");
    QString pageRange;
};

struct Snapshot {
    bool cupsAvailable = true;
    QString cupsError;
    QList<PrinterInfo> printers;
    QList<DetectedDevice> detectedDevices;
    QList<PrintJob> jobs;
    QList<PrintJob> completedJobs;
};

// Asynchronous interface to CUPS, IPP/SNMP supplies, eSCL scanning, and USB
// printer discovery. Kept abstract so unit tests and the UI test suite can
// inject an in-memory fake service.
class PrinterService : public QObject {
    Q_OBJECT

public:
    using ActionCallback = std::function<void(bool ok, const QString &error)>;
    using SnapshotCallback = std::function<void(const Snapshot &snapshot)>;
    using DriversCallback = std::function<void(bool ok, const QList<DriverInfo> &drivers, const QString &error)>;
    using DevicesCallback = std::function<void(bool ok, const QList<DetectedDevice> &devices, const QString &error)>;
    using ScanProgressCallback = std::function<void(int pageNumber, const QString &stage)>;
    using ScanFinishedCallback = std::function<void(const EsclScanResult &result)>;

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
    virtual void printColorTestPage(const QString &name, ActionCallback callback) = 0;
    virtual void printFile(const PrintFileRequest &request, ActionCallback callback) = 0;
    virtual void cancelJob(const QString &jobId, ActionCallback callback) = 0;
    virtual void cancelAllJobs(const QString &printerName, ActionCallback callback) = 0;
    virtual void holdJob(const QString &jobId, ActionCallback callback) = 0;
    virtual void releaseJob(const QString &jobId, ActionCallback callback) = 0;
    virtual void reprintJob(const QString &jobId, ActionCallback callback) = 0;
    virtual void savePrinterOptions(const QString &printerName, const PrinterOptions &options,
                                    ActionCallback callback) = 0;
    virtual void setPrinterSnmpHost(const QString &printerName, const QString &host) = 0;
    virtual void startScan(const EsclScanRequest &request, ScanProgressCallback onProgress,
                           ScanFinishedCallback onFinished) = 0;
    virtual void cancelScan() = 0;

signals:
    void hardwareChanged();
};

class QTimer;
class SnmpClient;

// Production service talking to CUPS CLI tools (with LC_ALL=C), ipptool,
// sysfs USB printer interfaces, SNMP v1 Printer-MIB, AirScan eSCL scanners,
// CUPS D-Bus notifications, and org.opensuse.CupsPkHelper.Mechanism.
class CupsPrinterService : public PrinterService {
    Q_OBJECT

public:
    explicit CupsPrinterService(QObject *parent = nullptr,
                                const QString &sysfsUsbPath = QStringLiteral("/sys/bus/usb/devices"),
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
    void printColorTestPage(const QString &name, ActionCallback callback) override;
    void printFile(const PrintFileRequest &request, ActionCallback callback) override;
    void cancelJob(const QString &jobId, ActionCallback callback) override;
    void cancelAllJobs(const QString &printerName, ActionCallback callback) override;
    void holdJob(const QString &jobId, ActionCallback callback) override;
    void releaseJob(const QString &jobId, ActionCallback callback) override;
    void reprintJob(const QString &jobId, ActionCallback callback) override;
    void savePrinterOptions(const QString &printerName, const PrinterOptions &options,
                            ActionCallback callback) override;
    void setPrinterSnmpHost(const QString &printerName, const QString &host) override;
    void startScan(const EsclScanRequest &request, ScanProgressCallback onProgress,
                   ScanFinishedCallback onFinished) override;
    void cancelScan() override;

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
    static QString friendlyPrinterName(const QString &queueName, const QString &printerInfo = {});
    static QList<DriverInfo> rankDrivers(const QList<DriverInfo> &drivers, const QString &deviceHint,
                                         const QString &filterText);
    static void applyIppPrinterAttributes(const QString &ipptoolOutput, PrinterInfo *printer);
    static QList<PrintJob> parseIppJobs(const QString &ipptoolOutput, const QString &printerName, bool completed);
    static QString friendlyMediaName(const QString &pwgMedia);
    static QString friendlyStateReason(const QString &reasonKeyword);
    static QString inferFileType(const QString &title);
    static QByteArray buildColorTestPostScript(const QString &printerName);
    static bool isUsbPrinterConnected(const PrinterInfo &printer, const QList<DetectedDevice> &usbDevices);
    static QString deriveWebUrl(const PrinterInfo &printer);
    static QList<TonerSupply> parseDellUsbStatusDeviceId(const QString &deviceId);
    static QList<TonerSupply> readUsbPrinterSupplies(const PrinterInfo &printer,
                                                     const QString &usbDevDir = QStringLiteral("/dev/usb"));

private slots:
    void onCupsDbusEvent();

private:
    void setupWatchers();
    void setupCupsDbusListener();
    void callCupsPkHelper(const QString &method, const QVariantList &args,
                          std::function<void(bool serviceAvailable, bool ok, const QString &error)> callback);
    void runPkexecLpadmin(const QStringList &args, ActionCallback callback);
    void enrichPrinterAsync(PrinterInfo *printer, std::function<void()> done);
    void probeNetworkReachability(const QString &host, int port, std::function<void(bool reachable)> done);

    void loadPrinterConfig();
    void savePrinterConfig() const;

    QString m_sysfsUsbPath;
    QString m_ppdDir;
    QString m_usbDevDir;
    QString m_configPath;
    QHash<QString, QString> m_snmpHosts;
    SnmpClient *m_snmp = nullptr;
    EsclScanner *m_scanner = nullptr;
    QTimer *m_dbusDebounce = nullptr;
};

// Demo service populated with rich, personal-data-free printers for screenshots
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
    void printColorTestPage(const QString &name, ActionCallback callback) override;
    void printFile(const PrintFileRequest &request, ActionCallback callback) override;
    void cancelJob(const QString &jobId, ActionCallback callback) override;
    void cancelAllJobs(const QString &printerName, ActionCallback callback) override;
    void holdJob(const QString &jobId, ActionCallback callback) override;
    void releaseJob(const QString &jobId, ActionCallback callback) override;
    void reprintJob(const QString &jobId, ActionCallback callback) override;
    void savePrinterOptions(const QString &printerName, const PrinterOptions &options,
                            ActionCallback callback) override;
    void setPrinterSnmpHost(const QString &printerName, const QString &host) override;
    void startScan(const EsclScanRequest &request, ScanProgressCallback onProgress,
                   ScanFinishedCallback onFinished) override;
    void cancelScan() override;

private:
    QList<PrinterInfo> m_printers;
    QList<DetectedDevice> m_detected;
    QList<PrintJob> m_jobs;
    QList<PrintJob> m_completedJobs;
    QList<DriverInfo> m_drivers;
    int m_nextJob = 44;
    bool m_scanCancelled = false;
};
