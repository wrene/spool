#pragma once

#include <QList>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <functional>

class QNetworkReply;

struct EsclScannerEndpoint {
    QString hostName;
    QString displayName;
    QString primaryUri;  // HTTPS eSCL base URL (preferred)
    QString fallbackUri; // Plain HTTP eSCL base URL if announced
    QStringList sources;
    QStringList colorModes;
    QList<int> resolutions;
    QStringList pageSizes;
    QStringList formats;
    bool available = false;
};

struct EsclScanRequest {
    QString primaryUri;
    QString fallbackUri;
    QString source = QStringLiteral("Auto");     // "Auto", "Glass", "Feeder"
    QString colorMode = QStringLiteral("Colour"); // "Colour", "Grey", "B&W"
    int dpi = 300;
    QString pageSize = QStringLiteral("A4");     // "A4", "Letter", "Legal", "Max"
    QString format = QStringLiteral("PDF");      // "PDF", "JPEG"
    QString outputDir;
};

struct EsclScanResult {
    bool ok = false;
    bool cancelled = false;
    QString filePath;
    QString folderPath;
    int pageCount = 0;
    QString error;
};

// AirScan / eSCL network scanner client matching omarchy-printer's protocol:
// discovers _uscans._tcp / _uscan._tcp via avahi-browse, queries capabilities
// and feeder status, posts ScanSettings XML, pulls pages until complete, and
// joins multi-page feeder PDFs via pdfunite when needed.
class EsclScanner : public QObject {
    Q_OBJECT

public:
    using DiscoverCallback = std::function<void(const QList<EsclScannerEndpoint> &scanners)>;
    using ProgressCallback = std::function<void(int pageNumber, const QString &stage)>;
    using ScanCallback = std::function<void(const EsclScanResult &result)>;

    explicit EsclScanner(QObject *parent = nullptr);
    ~EsclScanner() override;

    void discoverScanners(DiscoverCallback callback);
    void startScan(const EsclScanRequest &request, ProgressCallback onProgress, ScanCallback onFinished);
    void cancelScan();

    // Pure helpers exposed for deterministic unit tests.
    static QList<EsclScannerEndpoint> parseAvahiScanRecords(const QString &output);
    static void parseCapabilitiesXml(const QByteArray &xml, EsclScannerEndpoint *endpoint);
    static bool parseFeederLoadedFromStatusXml(const QByteArray &xml);
    static QByteArray buildScanSettingsXml(const QString &source, const QString &colorMode, int dpi,
                                           const QString &pageSize, const QString &format);
    static QString defaultScansDirectory();

private:
    void queryCapabilities(EsclScannerEndpoint endpoint, std::function<void(EsclScannerEndpoint)> done);
    void submitScanJob(const EsclScanRequest &request, const QString &baseUri, bool allowFallback,
                       ProgressCallback onProgress, ScanCallback onFinished);
    void pullNextDocument(const QString &jobLocation, const EsclScanRequest &request, QStringList savedTempFiles,
                          int pageIndex, ProgressCallback onProgress, ScanCallback onFinished);
    void finalizeScanFiles(const QStringList &savedTempFiles, const EsclScanRequest &request, ScanCallback onFinished);

    QNetworkAccessManager m_nam;
    QPointer<QNetworkReply> m_activeReply;
    QString m_activeJobLocation;
    bool m_cancelled = false;
};
