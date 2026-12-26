#include "esclscanner.h"

#include <QDateTime>
#include <QDir>
#include <QEventLoopLocker>
#include <QFile>
#include <QFileInfo>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QSaveFile>
#include <QSslError>
#include <QStandardPaths>
#include <QUrl>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <memory>

namespace {

constexpr qint64 kMaxScanDocBytes = 512LL * 1024 * 1024;
constexpr qint64 kMaxXmlBytes = 256 * 1024;

QString unescapeAvahi(const QString &raw) {
    QString out = raw;
    out.replace(QStringLiteral("\\032"), QStringLiteral(" "));
    out.replace(QStringLiteral("\\040"), QStringLiteral(" "));
    return out.trimmed();
}

void dimensionsForPageSize(const QString &pageSize, int *width300, int *height300) {
    // eSCL ScanRegion uses ThreeHundredthsOfInches (300 units = 1 inch).
    if (pageSize == QStringLiteral("Letter")) {
        *width300 = 2550;
        *height300 = 3300;
    } else if (pageSize == QStringLiteral("Legal")) {
        *width300 = 2550;
        *height300 = 4200;
    } else if (pageSize == QStringLiteral("Max")) {
        *width300 = 2550;
        *height300 = 3508;
    } else { // A4 default (210x297mm)
        *width300 = 2480;
        *height300 = 3508;
    }
}

QString uniqueScanPath(const QString &dirPath, const QString &ext) {
    QDir().mkpath(dirPath);
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH-mm-ss"));
    QString candidate = dirPath + QLatin1Char('/') + QStringLiteral("Scan %1.%2").arg(stamp, ext);
    for (int i = 2; QFileInfo::exists(candidate) && i < 1000; ++i)
        candidate = dirPath + QLatin1Char('/') + QStringLiteral("Scan %1 (%2).%3").arg(stamp).arg(i).arg(ext);
    return candidate;
}

} // namespace

EsclScanner::EsclScanner(QObject *parent) : QObject(parent) {
    // Local LAN printers routinely ship self-signed certificates on _uscans._tcp.
    connect(&m_nam, &QNetworkAccessManager::sslErrors, this,
            [](QNetworkReply *reply, const QList<QSslError> &) { reply->ignoreSslErrors(); });
}

EsclScanner::~EsclScanner() {
    cancelScan();
}

QString EsclScanner::defaultScansDirectory() {
    QString pictures = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    if (pictures.isEmpty())
        pictures = QDir::homePath() + QStringLiteral("/Pictures");
    return pictures + QStringLiteral("/Scans");
}

QList<EsclScannerEndpoint> EsclScanner::parseAvahiScanRecords(const QString &output) {
    QHash<QString, EsclScannerEndpoint> byHost;
    QStringList hostOrder;

    for (const QString &rawLine : output.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        if (!rawLine.startsWith(QStringLiteral("=")))
            continue;
        const QStringList cols = rawLine.split(QLatin1Char(';'));
        if (cols.size() < 10)
            continue;
        const QString serviceName = unescapeAvahi(cols[3]);
        const QString serviceType = cols[4].trimmed();
        const QString host = cols[6].trimmed();
        const QString address = cols[7].trimmed();
        const QString port = cols[8].trimmed();
        const QString txt = cols[9];

        if (host.isEmpty() || address.isEmpty() || port.isEmpty())
            continue;

        QString rs = QStringLiteral("eSCL");
        for (const QString &field : txt.split(QLatin1Char('"'))) {
            if (field.startsWith(QStringLiteral("rs="))) {
                const QString val = field.mid(3).trimmed();
                if (!val.isEmpty())
                    rs = val;
            }
        }
        while (rs.startsWith(QLatin1Char('/')))
            rs.remove(0, 1);

        const bool isTls = serviceType.contains(QStringLiteral("_uscans._tcp"));
        const QString scheme = isTls ? QStringLiteral("https") : QStringLiteral("http");
        const QString hostAddr = address.contains(QLatin1Char(':')) ? (QLatin1Char('[') + address + QLatin1Char(']')) : address;
        const QString baseUrl = QStringLiteral("%1://%2:%3/%4").arg(scheme, hostAddr, port, rs);

        const QString key = host.toLower();
        if (!byHost.contains(key)) {
            EsclScannerEndpoint ep;
            ep.hostName = host;
            ep.displayName = serviceName;
            ep.sources = {QStringLiteral("Auto"), QStringLiteral("Glass")};
            ep.colorModes = {QStringLiteral("Colour"), QStringLiteral("Grey"), QStringLiteral("B&W")};
            ep.resolutions = {100, 200, 300, 600};
            ep.pageSizes = {QStringLiteral("A4"), QStringLiteral("Letter"), QStringLiteral("Legal"), QStringLiteral("Max")};
            ep.formats = {QStringLiteral("PDF"), QStringLiteral("JPEG")};
            ep.available = true;
            byHost.insert(key, ep);
            hostOrder.append(key);
        }

        EsclScannerEndpoint &ep = byHost[key];
        if (isTls) {
            if (ep.primaryUri.isEmpty())
                ep.primaryUri = baseUrl;
        } else {
            if (ep.primaryUri.isEmpty())
                ep.primaryUri = baseUrl;
            else if (ep.fallbackUri.isEmpty())
                ep.fallbackUri = baseUrl;
        }
    }

    QList<EsclScannerEndpoint> result;
    for (const QString &k : hostOrder)
        result.append(byHost.value(k));
    return result;
}

void EsclScanner::parseCapabilitiesXml(const QByteArray &xml, EsclScannerEndpoint *endpoint) {
    if (!endpoint || xml.isEmpty() || xml.size() > kMaxXmlBytes)
        return;

    QXmlStreamReader reader(xml);
    reader.setNamespaceProcessing(false);
    auto localTag = [](QStringView raw) -> QStringView {
        const qsizetype colon = raw.lastIndexOf(QLatin1Char(':'));
        return colon >= 0 ? raw.mid(colon + 1) : raw;
    };
    bool hasPlaten = false;
    bool hasAdf = false;
    bool hasColor = false;
    bool hasGray = false;
    bool hasBw = false;
    bool hasPdf = false;
    bool hasJpeg = false;
    QSet<int> resSet;

    while (!reader.atEnd()) {
        reader.readNext();
        if (!reader.isStartElement())
            continue;
        const QStringView name = localTag(reader.name());
        if (name == QLatin1String("Platen")) {
            hasPlaten = true;
        } else if (name == QLatin1String("Adf")) {
            hasAdf = true;
        } else if (name == QLatin1String("ColorMode")) {
            const QString val = reader.readElementText().trimmed();
            if (val.contains(QStringLiteral("RGB"), Qt::CaseInsensitive))
                hasColor = true;
            else if (val.contains(QStringLiteral("Gray"), Qt::CaseInsensitive))
                hasGray = true;
            else if (val.contains(QStringLiteral("BlackAndWhite"), Qt::CaseInsensitive))
                hasBw = true;
        } else if (name == QLatin1String("DocumentFormat")) {
            const QString val = reader.readElementText().trimmed().toLower();
            if (val == QStringLiteral("application/pdf"))
                hasPdf = true;
            else if (val == QStringLiteral("image/jpeg"))
                hasJpeg = true;
        } else if (name == QLatin1String("XResolution")) {
            bool ok = false;
            const int r = reader.readElementText().trimmed().toInt(&ok);
            if (ok && (r == 100 || r == 200 || r == 300 || r == 600))
                resSet.insert(r);
        }
    }

    QStringList sources;
    if (hasPlaten && hasAdf)
        sources << QStringLiteral("Auto");
    if (hasPlaten || !hasAdf)
        sources << QStringLiteral("Glass");
    if (hasAdf)
        sources << QStringLiteral("Feeder");
    endpoint->sources = sources;

    QStringList modes;
    if (hasColor)
        modes << QStringLiteral("Colour");
    if (hasGray)
        modes << QStringLiteral("Grey");
    if (hasBw)
        modes << QStringLiteral("B&W");
    if (!modes.isEmpty())
        endpoint->colorModes = modes;

    QStringList formats;
    if (hasPdf)
        formats << QStringLiteral("PDF");
    if (hasJpeg)
        formats << QStringLiteral("JPEG");
    if (!formats.isEmpty())
        endpoint->formats = formats;

    if (!resSet.isEmpty()) {
        QList<int> list = resSet.values();
        std::sort(list.begin(), list.end());
        endpoint->resolutions = list;
    }
}

bool EsclScanner::parseFeederLoadedFromStatusXml(const QByteArray &xml) {
    if (xml.isEmpty() || xml.size() > kMaxXmlBytes)
        return false;
    QXmlStreamReader reader(xml);
    reader.setNamespaceProcessing(false);
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isStartElement()) {
            const QStringView raw = reader.name();
            const qsizetype colon = raw.lastIndexOf(QLatin1Char(':'));
            const QStringView local = colon >= 0 ? raw.mid(colon + 1) : raw;
            if (local == QLatin1String("AdfState")) {
                const QString text = reader.readElementText().trimmed();
                return text.compare(QStringLiteral("ScannerAdfLoaded"), Qt::CaseInsensitive) == 0;
            }
        }
    }
    return false;
}

QByteArray EsclScanner::buildScanSettingsXml(const QString &source, const QString &colorMode, int dpi,
                                             const QString &pageSize, const QString &format) {
    const QString inputSource = (source == QStringLiteral("Feeder")) ? QStringLiteral("Feeder") : QStringLiteral("Platen");
    QString esclColor = QStringLiteral("RGB24");
    if (colorMode == QStringLiteral("Grey"))
        esclColor = QStringLiteral("Grayscale8");
    else if (colorMode == QStringLiteral("B&W"))
        esclColor = QStringLiteral("BlackAndWhite1");

    const QString mime = (format == QStringLiteral("JPEG")) ? QStringLiteral("image/jpeg") : QStringLiteral("application/pdf");
    int w = 2480, h = 3508;
    dimensionsForPageSize(pageSize, &w, &h);
    const int safeDpi = (dpi == 100 || dpi == 200 || dpi == 300 || dpi == 600) ? dpi : 300;

    QByteArray out;
    QXmlStreamWriter writer(&out);
    writer.setAutoFormatting(true);
    writer.writeStartDocument();
    writer.writeStartElement(QStringLiteral("scan:ScanSettings"));
    writer.writeNamespace(QStringLiteral("http://schemas.hp.com/imaging/escl/2011/05/03"), QStringLiteral("scan"));
    writer.writeNamespace(QStringLiteral("http://www.pwg.org/schemas/2010/12/sm"), QStringLiteral("pwg"));

    writer.writeTextElement(QStringLiteral("pwg:Version"), QStringLiteral("2.6"));
    writer.writeTextElement(QStringLiteral("scan:Intent"), QStringLiteral("Document"));
    writer.writeTextElement(QStringLiteral("pwg:InputSource"), inputSource);
    writer.writeTextElement(QStringLiteral("scan:ColorMode"), esclColor);
    writer.writeTextElement(QStringLiteral("scan:XResolution"), QString::number(safeDpi));
    writer.writeTextElement(QStringLiteral("scan:YResolution"), QString::number(safeDpi));
    writer.writeTextElement(QStringLiteral("pwg:DocumentFormat"), mime);

    writer.writeStartElement(QStringLiteral("pwg:ScanRegions"));
    writer.writeStartElement(QStringLiteral("pwg:ScanRegion"));
    writer.writeTextElement(QStringLiteral("pwg:ContentRegionUnits"), QStringLiteral("escl:ThreeHundredthsOfInches"));
    writer.writeTextElement(QStringLiteral("pwg:XOffset"), QStringLiteral("0"));
    writer.writeTextElement(QStringLiteral("pwg:YOffset"), QStringLiteral("0"));
    writer.writeTextElement(QStringLiteral("pwg:Width"), QString::number(w));
    writer.writeTextElement(QStringLiteral("pwg:Height"), QString::number(h));
    writer.writeEndElement();
    writer.writeEndElement();

    writer.writeEndElement();
    writer.writeEndDocument();
    return out;
}

void EsclScanner::discoverScanners(DiscoverCallback callback) {
    const QString avahi = QStandardPaths::findExecutable(QStringLiteral("avahi-browse"));
    if (avahi.isEmpty()) {
        callback({});
        return;
    }

    auto combined = std::make_shared<QString>();
    auto remaining = std::make_shared<int>(2);
    auto finish = [this, combined, remaining, callback]() {
        if (--(*remaining) != 0)
            return;
        const QList<EsclScannerEndpoint> found = parseAvahiScanRecords(*combined);
        if (found.isEmpty()) {
            callback({});
            return;
        }
        auto enriched = std::make_shared<QList<EsclScannerEndpoint>>();
        auto capsLeft = std::make_shared<int>(found.size());
        for (const EsclScannerEndpoint &ep : found) {
            queryCapabilities(ep, [enriched, capsLeft, callback](EsclScannerEndpoint updated) {
                enriched->append(updated);
                if (--(*capsLeft) == 0)
                    callback(*enriched);
            });
        }
    };

    for (const QString &svc : {QStringLiteral("_uscans._tcp"), QStringLiteral("_uscan._tcp")}) {
        auto *proc = new QProcess(this);
        connect(proc, &QProcess::errorOccurred, this, [proc, finish](QProcess::ProcessError err) {
            if (err == QProcess::FailedToStart) {
                proc->deleteLater();
                finish();
            }
        });
        connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
                [proc, combined, finish](int, QProcess::ExitStatus) {
                    *combined += QString::fromUtf8(proc->readAllStandardOutput()) + QLatin1Char('\n');
                    proc->deleteLater();
                    finish();
                });
        proc->start(avahi, {QStringLiteral("-r"), QStringLiteral("-p"), QStringLiteral("-t"), svc});
    }
}

void EsclScanner::queryCapabilities(EsclScannerEndpoint endpoint, std::function<void(EsclScannerEndpoint)> done) {
    QNetworkRequest req(QUrl(endpoint.primaryUri + QStringLiteral("/ScannerCapabilities")));
    req.setTransferTimeout(2500);
    QNetworkReply *reply = m_nam.get(req);
    connect(reply, &QNetworkReply::finished, this, [reply, endpoint, done]() mutable {
        reply->deleteLater();
        if (reply->error() == QNetworkReply::NoError)
            parseCapabilitiesXml(reply->read(kMaxXmlBytes), &endpoint);
        done(endpoint);
    });
}

void EsclScanner::startScan(const EsclScanRequest &request, ProgressCallback onProgress, ScanCallback onFinished) {
    m_cancelled = false;
    m_activeJobLocation.clear();

    if (request.primaryUri.isEmpty()) {
        onFinished({false, false, {}, {}, 0, tr("No network scanner is available for this printer.")});
        return;
    }

    if (request.source == QStringLiteral("Auto")) {
        onProgress(0, tr("Checking scanner…"));
        QNetworkRequest statusReq(QUrl(request.primaryUri + QStringLiteral("/ScannerStatus")));
        statusReq.setTransferTimeout(4000);
        QNetworkReply *reply = m_nam.get(statusReq);
        m_activeReply = reply;
        connect(reply, &QNetworkReply::finished, this, [this, reply, request, onProgress, onFinished]() {
            reply->deleteLater();
            if (m_cancelled) {
                onFinished({false, true, {}, {}, 0, {}});
                return;
            }
            EsclScanRequest resolved = request;
            if (reply->error() == QNetworkReply::NoError) {
                const bool feederLoaded = parseFeederLoadedFromStatusXml(reply->read(kMaxXmlBytes));
                resolved.source = feederLoaded ? QStringLiteral("Feeder") : QStringLiteral("Glass");
                submitScanJob(resolved, resolved.primaryUri, !resolved.fallbackUri.isEmpty(), onProgress, onFinished);
            } else if (!request.fallbackUri.isEmpty()) {
                resolved.source = QStringLiteral("Glass");
                submitScanJob(resolved, request.fallbackUri, false, onProgress, onFinished);
            } else {
                resolved.source = QStringLiteral("Glass");
                submitScanJob(resolved, request.primaryUri, false, onProgress, onFinished);
            }
        });
        return;
    }

    submitScanJob(request, request.primaryUri, !request.fallbackUri.isEmpty(), onProgress, onFinished);
}

void EsclScanner::submitScanJob(const EsclScanRequest &request, const QString &baseUri, bool allowFallback,
                                ProgressCallback onProgress, ScanCallback onFinished) {
    if (m_cancelled) {
        onFinished({false, true, {}, {}, 0, {}});
        return;
    }
    onProgress(1, tr("Scanning page %1…").arg(1));
    QNetworkRequest req(QUrl(baseUri + QStringLiteral("/ScanJobs")));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("text/xml"));
    req.setTransferTimeout(15000);

    const QByteArray body =
        buildScanSettingsXml(request.source, request.colorMode, request.dpi, request.pageSize, request.format);
    QNetworkReply *reply = m_nam.post(req, body);
    m_activeReply = reply;

    connect(reply, &QNetworkReply::finished, this,
            [this, reply, request, baseUri, allowFallback, onProgress, onFinished]() {
                reply->deleteLater();
                if (m_cancelled) {
                    onFinished({false, true, {}, {}, 0, {}});
                    return;
                }
                const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                QString location = reply->header(QNetworkRequest::LocationHeader).toString().trimmed();
                if (reply->error() != QNetworkReply::NoError || (status != 201 && status != 200) || location.isEmpty()) {
                    if (allowFallback && !request.fallbackUri.isEmpty()) {
                        submitScanJob(request, request.fallbackUri, false, onProgress, onFinished);
                        return;
                    }
                    onFinished({false, false, {}, {}, 0,
                                reply->errorString().isEmpty() ? tr("Scanner rejected the scan request.") : reply->errorString()});
                    return;
                }

                if (location.startsWith(QLatin1Char('/'))) {
                    QUrl base(baseUri);
                    location = QStringLiteral("%1://%2:%3%4")
                                   .arg(base.scheme(), base.host())
                                   .arg(base.port(base.scheme() == QStringLiteral("https") ? 443 : 80))
                                   .arg(location);
                }
                while (location.endsWith(QLatin1Char('/')))
                    location.chop(1);

                m_activeJobLocation = location;
                pullNextDocument(location, request, {}, 1, onProgress, onFinished);
            });
}

void EsclScanner::pullNextDocument(const QString &jobLocation, const EsclScanRequest &request,
                                   QStringList savedTempFiles, int pageIndex, ProgressCallback onProgress,
                                   ScanCallback onFinished) {
    if (m_cancelled) {
        for (const QString &f : savedTempFiles)
            QFile::remove(f);
        onFinished({false, true, {}, {}, 0, {}});
        return;
    }

    onProgress(pageIndex, tr("Scanning page %1…").arg(pageIndex));
    QNetworkRequest req(QUrl(jobLocation + QStringLiteral("/NextDocument")));
    req.setTransferTimeout(60000);
    QNetworkReply *reply = m_nam.get(req);
    m_activeReply = reply;

    connect(reply, &QNetworkReply::finished, this,
            [this, reply, jobLocation, request, savedTempFiles, pageIndex, onProgress, onFinished]() mutable {
                reply->deleteLater();
                if (m_cancelled) {
                    for (const QString &f : savedTempFiles)
                        QFile::remove(f);
                    onFinished({false, true, {}, {}, 0, {}});
                    return;
                }

                const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                if (status == 404 || status == 204) {
                    // End of feeder stack or single platen page complete.
                    m_activeJobLocation.clear();
                    if (savedTempFiles.isEmpty()) {
                        onFinished({false, false, {}, {}, 0, tr("Scanner returned no pages.")});
                    } else {
                        finalizeScanFiles(savedTempFiles, request, onFinished);
                    }
                    return;
                }

                if (reply->error() != QNetworkReply::NoError) {
                    if (!savedTempFiles.isEmpty()) {
                        finalizeScanFiles(savedTempFiles, request, onFinished);
                        return;
                    }
                    onFinished({false, false, {}, {}, 0, reply->errorString()});
                    return;
                }

                const QByteArray payload = reply->read(kMaxScanDocBytes + 1);
                if (payload.isEmpty() || payload.size() > kMaxScanDocBytes) {
                    for (const QString &f : savedTempFiles)
                        QFile::remove(f);
                    onFinished({false, false, {}, {}, 0, tr("Scanned document exceeded the size limit.")});
                    return;
                }

                const QString outDir = request.outputDir.isEmpty() ? defaultScansDirectory() : request.outputDir;
                const QString ext = request.format == QStringLiteral("JPEG") ? QStringLiteral("jpg") : QStringLiteral("pdf");
                const QString path = uniqueScanPath(outDir, ext);

                QSaveFile out(path);
                out.setDirectWriteFallback(false);
                if (!out.open(QIODevice::WriteOnly) || out.write(payload) != payload.size() || !out.commit()) {
                    for (const QString &f : savedTempFiles)
                        QFile::remove(f);
                    onFinished({false, false, {}, {}, 0, tr("Could not save the scanned file.")});
                    return;
                }
                savedTempFiles.append(path);

                // Platen only yields one page; Feeder continues pulling until 404.
                if (request.source == QStringLiteral("Feeder")) {
                    pullNextDocument(jobLocation, request, savedTempFiles, pageIndex + 1, onProgress, onFinished);
                } else {
                    m_activeJobLocation.clear();
                    finalizeScanFiles(savedTempFiles, request, onFinished);
                }
            });
}

void EsclScanner::finalizeScanFiles(const QStringList &savedTempFiles, const EsclScanRequest &request,
                                    ScanCallback onFinished) {
    const QString outDir = request.outputDir.isEmpty() ? defaultScansDirectory() : request.outputDir;
    if (savedTempFiles.size() <= 1 || request.format != QStringLiteral("PDF")) {
        onFinished({true, false, savedTempFiles.last(), outDir, static_cast<int>(savedTempFiles.size()), {}});
        return;
    }

    const QString pdfunite = QStandardPaths::findExecutable(QStringLiteral("pdfunite"));
    if (pdfunite.isEmpty()) {
        onFinished({true, false, savedTempFiles.last(), outDir, static_cast<int>(savedTempFiles.size()), {}});
        return;
    }

    const QString merged = uniqueScanPath(outDir, QStringLiteral("pdf"));
    QStringList args = savedTempFiles;
    args.append(merged);

    auto locker = std::make_shared<QEventLoopLocker>();
    auto *proc = new QProcess(this);
    connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [proc, locker, savedTempFiles, merged, outDir, onFinished](int code, QProcess::ExitStatus status) {
                proc->deleteLater();
                if (status == QProcess::NormalExit && code == 0 && QFileInfo::exists(merged)) {
                    for (const QString &f : savedTempFiles)
                        QFile::remove(f);
                    onFinished({true, false, merged, outDir, static_cast<int>(savedTempFiles.size()), {}});
                } else {
                    onFinished({true, false, savedTempFiles.last(), outDir, static_cast<int>(savedTempFiles.size()), {}});
                }
            });
    proc->start(pdfunite, args);
}

void EsclScanner::cancelScan() {
    m_cancelled = true;
    if (m_activeReply) {
        m_activeReply->abort();
        m_activeReply = nullptr;
    }
    if (!m_activeJobLocation.isEmpty()) {
        QNetworkRequest delReq{QUrl(m_activeJobLocation)};
        delReq.setTransferTimeout(3000);
        QNetworkReply *reply = m_nam.deleteResource(delReq);
        connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
        m_activeJobLocation.clear();
    }
}
