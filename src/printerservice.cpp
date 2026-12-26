#include "printerservice.h"
#include "snmpclient.h"

#include <QDBusConnection>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDateTime>
#include <QDir>
#include <QEventLoopLocker>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>
#include <algorithm>
#include <fcntl.h>
#include <memory>
#include <sys/ioctl.h>
#include <unistd.h>

namespace {

constexpr auto kCupsHelperService = "org.opensuse.CupsPkHelper.Mechanism";
constexpr auto kCupsHelperPath = "/";
constexpr auto kCupsHelperInterface = "org.opensuse.CupsPkHelper.Mechanism";

QProcessEnvironment cLocaleEnv() {
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
    env.insert(QStringLiteral("LANG"), QStringLiteral("C"));
    return env;
}

QString readTrimmedFile(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(file.readAll()).trimmed();
}

void runProcessAsync(QObject *parent, const QString &program, const QStringList &args,
                     const QByteArray &stdinData,
                     std::function<void(int exitCode, QProcess::ExitStatus status, const QString &stdoutText,
                                        const QString &stderrText, QProcess::ProcessError startError, bool started)>
                         callback,
                     int timeoutMs = 15000) {
    auto *proc = new QProcess(parent);
    proc->setProcessEnvironment(cLocaleEnv());
    auto finished = std::make_shared<bool>(false);
    auto *timer = new QTimer(proc);
    timer->setSingleShot(true);

    QObject::connect(timer, &QTimer::timeout, parent, [proc, finished, callback]() {
        if (*finished)
            return;
        *finished = true;
        proc->kill();
        proc->deleteLater();
        callback(-1, QProcess::CrashExit, {}, QStringLiteral("Timed out"), QProcess::Timedout, false);
    });

    QObject::connect(proc, &QProcess::errorOccurred, parent,
                     [proc, timer, finished, callback](QProcess::ProcessError err) {
                         if (*finished)
                             return;
                         if (err == QProcess::FailedToStart) {
                             *finished = true;
                             timer->stop();
                             const QString errText = proc->errorString();
                             proc->deleteLater();
                             callback(-1, QProcess::CrashExit, {}, errText, err, false);
                         }
                     });

    QObject::connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), parent,
                     [proc, timer, finished, callback](int code, QProcess::ExitStatus status) {
                         if (*finished)
                             return;
                         *finished = true;
                         timer->stop();
                         const QString out = QString::fromUtf8(proc->readAllStandardOutput());
                         const QString err = QString::fromUtf8(proc->readAllStandardError());
                         proc->deleteLater();
                         callback(code, status, out, err, QProcess::UnknownError, true);
                     });

    if (timeoutMs > 0)
        timer->start(timeoutMs);
    proc->start(program, args);
    if (!stdinData.isEmpty()) {
        proc->write(stdinData);
        proc->closeWriteChannel();
    }
}

bool isCupsUnavailableError(const QString &stderrText) {
    const QString lower = stderrText.toLower();
    return lower.contains(QStringLiteral("connection refused"))
        || lower.contains(QStringLiteral("bad file descriptor"))
        || lower.contains(QStringLiteral("scheduler is not running"))
        || lower.contains(QStringLiteral("unable to connect to server"))
        || lower.contains(QStringLiteral("no such file or directory"));
}

QString numericJobId(const QString &jobId) {
    const qsizetype dash = jobId.lastIndexOf(QLatin1Char('-'));
    return dash >= 0 ? jobId.mid(dash + 1) : jobId;
}

QString sanitizeColorHex(const QString &raw, const QString &name) {
    const QString trimmed = raw.trimmed();
    static const QRegularExpression hexRe(QStringLiteral("^#[0-9A-Fa-f]{6}$"));
    if (hexRe.match(trimmed).hasMatch()) {
        // Pure #000000 is invisible on dark tracks; lift black slightly for legibility.
        if (trimmed.compare(QStringLiteral("#000000"), Qt::CaseInsensitive) == 0)
            return QStringLiteral("#D4D4D8");
        return trimmed.toUpper();
    }
    return SnmpClient::inferColorHexFromName(name);
}

QString normalizeSupplyType(const QString &ippType, const QString &name) {
    const QString lower = ippType.toLower();
    if (lower.contains(QStringLiteral("waste")))
        return QStringLiteral("waste");
    if (lower.contains(QStringLiteral("opc")) || lower.contains(QStringLiteral("drum"))
        || lower.contains(QStringLiteral("developer")))
        return QStringLiteral("drum");
    if (lower.contains(QStringLiteral("fuser")) || lower.contains(QStringLiteral("transfer")))
        return QStringLiteral("fuser");
    if (lower.contains(QStringLiteral("ink")))
        return QStringLiteral("ink");
    if (lower.contains(QStringLiteral("toner")))
        return QStringLiteral("toner");
    return SnmpClient::inferSupplyTypeFromName(name);
}

QString normalizePaperKeywordToCupsOption(const QString &paper) {
    if (paper == QStringLiteral("Letter"))
        return QStringLiteral("na_letter_8.5x11in");
    if (paper == QStringLiteral("Legal"))
        return QStringLiteral("na_legal_8.5x14in");
    if (paper == QStringLiteral("A5"))
        return QStringLiteral("iso_a5_148x210mm");
    if (paper == QStringLiteral("A3"))
        return QStringLiteral("iso_a3_297x420mm");
    if (paper == QStringLiteral("Executive"))
        return QStringLiteral("na_executive_7.25x10.5in");
    return QStringLiteral("iso_a4_210x297mm");
}

QString extractNetworkHost(const QString &uri, int *outPort) {
    QUrl url(uri);
    const QString scheme = url.scheme().toLower();
    if (scheme != QStringLiteral("ipp") && scheme != QStringLiteral("ipps") && scheme != QStringLiteral("http")
        && scheme != QStringLiteral("https") && scheme != QStringLiteral("socket") && scheme != QStringLiteral("lpd"))
        return {};
    if (outPort) {
        int defaultPort = 631;
        if (scheme == QStringLiteral("ipps") || scheme == QStringLiteral("https"))
            defaultPort = 443;
        else if (scheme == QStringLiteral("http"))
            defaultPort = 80;
        else if (scheme == QStringLiteral("socket"))
            defaultPort = 9100;
        else if (scheme == QStringLiteral("lpd"))
            defaultPort = 515;
        *outPort = url.port(defaultPort);
    }
    return url.host();
}

} // namespace

CupsPrinterService::CupsPrinterService(QObject *parent, const QString &sysfsUsbPath, const QString &ppdDir,
                                       const QString &usbDevDir)
    : PrinterService(parent),
      m_sysfsUsbPath(sysfsUsbPath),
      m_ppdDir(ppdDir),
      m_usbDevDir(usbDevDir),
      m_configPath(QStandardPaths::writableLocation(QStandardPaths::ConfigLocation)
                   + QStringLiteral("/spool/printers.json")),
      m_snmp(new SnmpClient(this)),
      m_scanner(new EsclScanner(this)) {
    loadPrinterConfig();
    setupWatchers();
    setupCupsDbusListener();
}

void CupsPrinterService::loadPrinterConfig() {
    m_snmpHosts.clear();
    QFile file(m_configPath);
    if (!file.open(QIODevice::ReadOnly))
        return;
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    for (auto it = root.begin(); it != root.end(); ++it) {
        const QString host = it.value().toObject().value(QStringLiteral("snmpHost")).toString().trimmed();
        if (!host.isEmpty())
            m_snmpHosts.insert(it.key(), host);
    }
}

void CupsPrinterService::savePrinterConfig() const {
    if (m_configPath.isEmpty())
        return;
    QDir().mkpath(QFileInfo(m_configPath).absolutePath());
    QJsonObject root;
    for (auto it = m_snmpHosts.constBegin(); it != m_snmpHosts.constEnd(); ++it) {
        if (it.value().trimmed().isEmpty())
            continue;
        QJsonObject entry;
        entry.insert(QStringLiteral("snmpHost"), it.value().trimmed());
        root.insert(it.key(), entry);
    }
    QSaveFile out(m_configPath);
    out.setDirectWriteFallback(false);
    if (out.open(QIODevice::WriteOnly)) {
        out.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
        out.commit();
    }
}

void CupsPrinterService::setPrinterSnmpHost(const QString &printerName, const QString &host) {
    const QString clean = host.trimmed();
    if (clean.isEmpty())
        m_snmpHosts.remove(printerName);
    else
        m_snmpHosts.insert(printerName, clean);
    savePrinterConfig();
}

CupsPrinterService::~CupsPrinterService() {
    for (QProcess *proc : findChildren<QProcess *>()) {
        proc->disconnect();
        if (proc->state() != QProcess::NotRunning) {
            proc->kill();
            proc->waitForFinished(500);
        }
    }
}

void CupsPrinterService::setupWatchers() {
    auto *watcher = new QFileSystemWatcher(this);
    auto *debounce = new QTimer(this);
    debounce->setSingleShot(true);
    debounce->setInterval(250);

    auto rearm = [this, watcher] {
        const auto existing = watcher->files() + watcher->directories();
        if (!existing.isEmpty())
            watcher->removePaths(existing);

        auto watchNearest = [watcher](const QString &target) {
            QString path = target;
            while (!QFileInfo::exists(path) && path != QStringLiteral("/"))
                path = QFileInfo(path).absolutePath();
            if (QFileInfo::exists(path) && path != QStringLiteral("/"))
                watcher->addPath(path);
        };
        if (!m_usbDevDir.isEmpty())
            watchNearest(m_usbDevDir);
        if (!m_ppdDir.isEmpty())
            watchNearest(m_ppdDir);
    };

    connect(watcher, &QFileSystemWatcher::directoryChanged, this, [debounce](const QString &) { debounce->start(); });
    connect(watcher, &QFileSystemWatcher::fileChanged, this, [debounce](const QString &) { debounce->start(); });
    connect(debounce, &QTimer::timeout, this, [this, rearm] {
        rearm();
        emit hardwareChanged();
    });

    rearm();
}

void CupsPrinterService::setupCupsDbusListener() {
    m_dbusDebounce = new QTimer(this);
    m_dbusDebounce->setSingleShot(true);
    m_dbusDebounce->setInterval(300);
    connect(m_dbusDebounce, &QTimer::timeout, this, &PrinterService::hardwareChanged);

    QDBusConnection bus = QDBusConnection::systemBus();
    if (!bus.isConnected())
        return;

    const QString iface = QStringLiteral("org.cups.cupsd.Notifier");
    const QString path = QStringLiteral("/org/cups/cupsd/Notifier");
    for (const char *sig : {"JobCreated", "JobCompleted", "JobState", "PrinterStateChanged", "PrinterAdded",
                            "PrinterDeleted", "PrinterModified"}) {
        bus.connect(QString(), path, iface, QString::fromLatin1(sig), this, SLOT(onCupsDbusEvent()));
    }
}

void CupsPrinterService::onCupsDbusEvent() {
    if (m_dbusDebounce)
        m_dbusDebounce->start();
}

QString CupsPrinterService::readPpdNickName(const QString &ppdPath) {
    QFile file(ppdPath);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    static const QRegularExpression nickRe("^\\*NickName:\\s*\"([^\"]+)\"");
    static const QRegularExpression modelRe("^\\*ModelName:\\s*\"([^\"]+)\"");
    QString modelFallback;
    int linesRead = 0;
    while (!file.atEnd() && linesRead < 120) {
        ++linesRead;
        const QString line = QString::fromUtf8(file.readLine()).trimmed();
        if (const auto m = nickRe.match(line); m.hasMatch())
            return m.captured(1).trimmed();
        if (modelFallback.isEmpty()) {
            if (const auto m = modelRe.match(line); m.hasMatch())
                modelFallback = m.captured(1).trimmed();
        }
    }
    return modelFallback;
}

QString CupsPrinterService::parseLpoptionsModel(const QString &output) {
    static const QRegularExpression quotedRe("(?:^|\\s)printer-make-and-model='([^']*)'");
    if (const auto m = quotedRe.match(output); m.hasMatch())
        return m.captured(1).trimmed();
    static const QRegularExpression bareRe("(?:^|\\s)printer-make-and-model=(\\S+)");
    if (const auto m = bareRe.match(output); m.hasMatch())
        return m.captured(1).trimmed();
    return {};
}

QString CupsPrinterService::buildUsbUri(const QString &manufacturer, const QString &product, const QString &serial) {
    const QString make = manufacturer.trimmed().isEmpty() ? QStringLiteral("Unknown") : manufacturer.trimmed();
    const QString prod = product.trimmed().isEmpty() ? QStringLiteral("Printer") : product.trimmed();
    QString uri = QStringLiteral("usb://%1/%2")
                      .arg(QString::fromUtf8(QUrl::toPercentEncoding(make)),
                           QString::fromUtf8(QUrl::toPercentEncoding(prod)));
    if (!serial.trimmed().isEmpty()) {
        uri += QStringLiteral("?serial=%1").arg(QString::fromUtf8(QUrl::toPercentEncoding(serial.trimmed())));
    }
    return uri;
}

QString CupsPrinterService::sanitizeQueueName(const QString &raw) {
    QString out;
    bool prevUnderscore = false;
    for (const QChar c : raw.trimmed()) {
        if ((c >= QLatin1Char('A') && c <= QLatin1Char('Z')) || (c >= QLatin1Char('a') && c <= QLatin1Char('z'))
            || (c >= QLatin1Char('0') && c <= QLatin1Char('9')) || c == QLatin1Char('-')) {
            out += c;
            prevUnderscore = false;
        } else if (!prevUnderscore && !out.isEmpty()) {
            out += QLatin1Char('_');
            prevUnderscore = true;
        }
    }
    while (out.endsWith(QLatin1Char('_')) || out.endsWith(QLatin1Char('-')))
        out.chop(1);
    if (out.isEmpty())
        out = QStringLiteral("Printer");
    if (out.size() > 64)
        out.truncate(64);
    return out;
}

QString CupsPrinterService::friendlyPrinterName(const QString &queueName, const QString &printerInfo) {
    const QString info = printerInfo.trimmed();
    if (!info.isEmpty() && !info.contains(QLatin1Char('_')))
        return info;
    QString clean = info.isEmpty() ? queueName.trimmed() : info;
    clean.replace(QLatin1Char('_'), QLatin1Char(' '));
    return clean.simplified();
}

QString CupsPrinterService::friendlyMediaName(const QString &pwgMedia) {
    const QString m = pwgMedia.trimmed().toLower();
    if (m.contains(QStringLiteral("iso_a4")) || m == QStringLiteral("a4"))
        return QStringLiteral("A4");
    if (m.contains(QStringLiteral("na_letter")) || m == QStringLiteral("letter"))
        return QStringLiteral("Letter");
    if (m.contains(QStringLiteral("na_legal")) || m == QStringLiteral("legal"))
        return QStringLiteral("Legal");
    if (m.contains(QStringLiteral("iso_a3")) || m == QStringLiteral("a3"))
        return QStringLiteral("A3");
    if (m.contains(QStringLiteral("iso_a5")) || m == QStringLiteral("a5"))
        return QStringLiteral("A5");
    if (m.contains(QStringLiteral("executive")))
        return QStringLiteral("Executive");
    if (m.contains(QStringLiteral("number-10")) || m.contains(QStringLiteral("env")))
        return QStringLiteral("Envelope");
    return {};
}

QString CupsPrinterService::friendlyStateReason(const QString &reasonKeyword) {
    QString k = reasonKeyword.trimmed().toLower();
    for (const QString &suffix : {QStringLiteral("-error"), QStringLiteral("-warning"), QStringLiteral("-report")}) {
        if (k.endsWith(suffix))
            k.chop(suffix.size());
    }
    if (k.isEmpty() || k == QStringLiteral("none") || k == QStringLiteral("paused")
        || k == QStringLiteral("moving-to-paused"))
        return {};
    if (k.contains(QStringLiteral("media-jam")))
        return tr("Paper jam");
    if (k.contains(QStringLiteral("media-empty")) || k.contains(QStringLiteral("media-needed")))
        return tr("Out of paper");
    if (k.contains(QStringLiteral("media-low")))
        return tr("Paper low");
    if (k.contains(QStringLiteral("toner-empty")) || k.contains(QStringLiteral("marker-supply-empty")))
        return tr("Toner empty");
    if (k.contains(QStringLiteral("toner-low")) || k.contains(QStringLiteral("marker-supply-low")))
        return tr("Toner low");
    if (k.contains(QStringLiteral("cover-open")) || k.contains(QStringLiteral("door-open"))
        || k.contains(QStringLiteral("interlock-open")))
        return tr("Cover open");
    if (k.contains(QStringLiteral("output-area-full")) || k.contains(QStringLiteral("marker-waste-full")))
        return tr("Output tray or waste bin full");
    if (k.contains(QStringLiteral("offline")) || k.contains(QStringLiteral("connecting-to-device"))
        || k.contains(QStringLiteral("cups-missing-filter")))
        return tr("Printer unreachable or offline");
    return {};
}

QString CupsPrinterService::inferFileType(const QString &title) {
    const QString lower = title.trimmed().toLower();
    if (lower.endsWith(QStringLiteral(".pdf")) || lower.contains(QStringLiteral("test page")))
        return QStringLiteral("pdf");
    if (lower.endsWith(QStringLiteral(".png")) || lower.endsWith(QStringLiteral(".jpg"))
        || lower.endsWith(QStringLiteral(".jpeg")) || lower.endsWith(QStringLiteral(".webp"))
        || lower.endsWith(QStringLiteral(".tif")) || lower.endsWith(QStringLiteral(".tiff")))
        return QStringLiteral("image");
    if (lower.endsWith(QStringLiteral(".txt")) || lower.endsWith(QStringLiteral(".md"))
        || lower.endsWith(QStringLiteral(".log")) || lower.endsWith(QStringLiteral(".csv")))
        return QStringLiteral("text");
    return QStringLiteral("doc");
}

bool CupsPrinterService::isUsbPrinterConnected(const PrinterInfo &printer, const QList<DetectedDevice> &usbDevices) {
    if (!printer.uri.startsWith(QStringLiteral("usb://"), Qt::CaseInsensitive))
        return true;
    for (const DetectedDevice &d : usbDevices) {
        if (printer.uri.compare(d.uri, Qt::CaseInsensitive) == 0)
            return true;
        if (!d.serial.isEmpty()) {
            const QString enc = QString::fromUtf8(QUrl::toPercentEncoding(d.serial));
            if (printer.uri.contains(QStringLiteral("serial=") + d.serial, Qt::CaseInsensitive)
                || printer.uri.contains(QStringLiteral("serial=") + enc, Qt::CaseInsensitive))
                return true;
        }
    }
    return false;
}

QList<TonerSupply> CupsPrinterService::parseDellUsbStatusDeviceId(const QString &deviceId) {
    if (deviceId.isEmpty())
        return {};
    static const QRegularExpression stsRe(QStringLiteral("(?:^|;)STS:([^;]+)"));
    const auto m = stsRe.match(deviceId);
    if (!m.hasMatch())
        return {};

    // Only decode the known Dell / Fuji Xerox HBPL 58-byte status layout.
    const bool isKnownEngine = deviceId.contains(QStringLiteral("HBPL"), Qt::CaseInsensitive)
                            || deviceId.contains(QStringLiteral("Dell"), Qt::CaseInsensitive)
                            || deviceId.contains(QStringLiteral("Xerox"), Qt::CaseInsensitive);
    if (!isKnownEngine)
        return {};

    const QByteArray raw = QByteArray::fromBase64(m.captured(1).trimmed().toLatin1());
    if (raw.size() < 24)
        return {};

    // Offsets 0x10..0x17 hold four (level%, statusFlag) pairs in engine slot order:
    // Yellow (0x10), Magenta (0x12), Cyan (0x14), Black (0x16).
    // Present them in standard CMYK display order: Black, Cyan, Magenta, Yellow.
    struct SlotSpec {
        int offset;
        const char *name;
        const char *colorHex;
    };
    static const SlotSpec kSlots[] = {
        {0x16, "Black", "#D4D4D8"},
        {0x14, "Cyan", "#00BCD4"},
        {0x12, "Magenta", "#E91E63"},
        {0x10, "Yellow", "#FFD600"},
    };

    QList<TonerSupply> supplies;
    supplies.reserve(4);
    for (const SlotSpec &spec : kSlots) {
        const int rawLevel = static_cast<quint8>(raw.at(spec.offset));
        const int flag = static_cast<quint8>(raw.at(spec.offset + 1));
        if (rawLevel > 100)
            continue;
        TonerSupply s;
        s.name = QString::fromLatin1(spec.name);
        s.colorHex = QString::fromLatin1(spec.colorHex);
        s.level = rawLevel;
        s.type = QStringLiteral("toner");
        // Flag low nibble >= 0x06 (e.g. 0x26 on Dell C1660w) signals near-end / empty.
        s.isLow = (rawLevel <= 20) || ((flag & 0x0F) >= 0x06);
        supplies.append(s);
    }
    return supplies;
}

QList<TonerSupply> CupsPrinterService::readUsbPrinterSupplies(const PrinterInfo &printer, const QString &usbDevDir) {
    if (!printer.uri.startsWith(QStringLiteral("usb://"), Qt::CaseInsensitive))
        return {};

    QDir dir(usbDevDir);
    if (!dir.exists())
        return {};

    // Linux usblp LPIOC_GET_DEVICE_ID(1024): _IOC(_IOC_READ, 'P', 1, 1024)
    constexpr unsigned long kBufLen = 1024;
    constexpr unsigned long kLpiocGetDeviceId = (2UL << 30) | (kBufLen << 16) | (static_cast<unsigned long>('P') << 8) | 1UL;

    const QUrl uriUrl(printer.uri);
    const QString uriPath = QUrl::fromPercentEncoding(uriUrl.path().toUtf8()).toLower();
    const QString uriHost = QUrl::fromPercentEncoding(uriUrl.host().toUtf8()).toLower();

    const QStringList entries = dir.entryList({QStringLiteral("lp*")}, QDir::System | QDir::Readable, QDir::Name);
    for (const QString &entry : entries) {
        const QByteArray devPath = dir.filePath(entry).toLocal8Bit();
        const int fd = ::open(devPath.constData(), O_RDONLY | O_NONBLOCK);
        if (fd < 0)
            continue;
        unsigned char buf[kBufLen] = {};
        const int rc = ::ioctl(fd, kLpiocGetDeviceId, buf);
        ::close(fd);
        if (rc < 0)
            continue;

        const unsigned int totalLen = (static_cast<unsigned int>(buf[0]) << 8) | static_cast<unsigned int>(buf[1]);
        if (totalLen <= 2)
            continue;
        const int strLen = static_cast<int>(std::min<unsigned long>(totalLen - 2, kBufLen - 2));
        const QString devId = QString::fromLatin1(reinterpret_cast<const char *>(buf + 2), strLen);

        // Verify this /dev/usb/lp* node matches the configured USB printer.
        const QString devIdLower = devId.toLower();
        const bool hostMatches = uriHost.isEmpty() || devIdLower.contains(uriHost);
        QString modelPart = uriPath;
        while (modelPart.startsWith(QLatin1Char('/')))
            modelPart.remove(0, 1);
        const bool modelMatches = modelPart.isEmpty() || devIdLower.contains(modelPart);
        if (!hostMatches && !modelMatches)
            continue;

        const QList<TonerSupply> supplies = parseDellUsbStatusDeviceId(devId);
        if (!supplies.isEmpty())
            return supplies;
    }
    return {};
}

QString CupsPrinterService::deriveWebUrl(const PrinterInfo &printer) {
    if (!printer.snmpHost.trimmed().isEmpty())
        return QStringLiteral("http://%1/").arg(printer.snmpHost.trimmed());
    if (!printer.webUrl.isEmpty() && !printer.webUrl.startsWith(QStringLiteral("http://localhost:631")))
        return printer.webUrl;
    const QString host = extractNetworkHost(printer.uri, nullptr);
    if (!host.isEmpty() && host != QStringLiteral("localhost") && host != QStringLiteral("127.0.0.1"))
        return QStringLiteral("http://%1/").arg(host);
    if (!printer.webUrl.isEmpty())
        return printer.webUrl;
    return QStringLiteral("http://localhost:631/printers/%1")
        .arg(QString::fromUtf8(QUrl::toPercentEncoding(printer.name)));
}

void CupsPrinterService::applyIppPrinterAttributes(const QString &ipptoolOutput, PrinterInfo *printer) {
    if (!printer || ipptoolOutput.isEmpty())
        return;

    static const QRegularExpression attrRe(QStringLiteral("^\\s*([a-z0-9-]+)\\s+\\([^)]+\\)\\s*=\\s*(.*)$"));

    QStringList markerNames;
    QStringList markerLevels;
    QStringList markerColors;
    QStringList markerTypes;
    QString mediaReady;
    QString mediaDefault;

    for (const QString &line : ipptoolOutput.split(QLatin1Char('\n'))) {
        const auto m = attrRe.match(line);
        if (!m.hasMatch())
            continue;
        const QString key = m.captured(1).trimmed();
        const QString val = m.captured(2).trimmed();

        if (key == QStringLiteral("marker-names")) {
            markerNames = val.split(QLatin1Char(','), Qt::SkipEmptyParts);
        } else if (key == QStringLiteral("marker-levels")) {
            markerLevels = val.split(QLatin1Char(','), Qt::SkipEmptyParts);
        } else if (key == QStringLiteral("marker-colors")) {
            markerColors = val.split(QLatin1Char(','), Qt::SkipEmptyParts);
        } else if (key == QStringLiteral("marker-types")) {
            markerTypes = val.split(QLatin1Char(','), Qt::SkipEmptyParts);
        } else if (key == QStringLiteral("media-ready")) {
            mediaReady = val;
        } else if (key == QStringLiteral("media-default")) {
            mediaDefault = val;
        } else if (key == QStringLiteral("media-supported")) {
            QStringList sizes;
            for (const QString &tok : val.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                const QString friendly = friendlyMediaName(tok);
                if (!friendly.isEmpty() && friendly != QStringLiteral("Envelope") && !sizes.contains(friendly))
                    sizes.append(friendly);
            }
            if (!sizes.isEmpty())
                printer->options.supportedPaperSizes = sizes;
        } else if (key == QStringLiteral("printer-info") && !val.isEmpty()) {
            printer->displayName = friendlyPrinterName(printer->name, val);
        } else if (key == QStringLiteral("printer-make-and-model") && printer->model.isEmpty() && !val.isEmpty()) {
            printer->model = val;
        } else if (key == QStringLiteral("printer-more-info") && !val.isEmpty()
                   && (val.startsWith(QStringLiteral("http://")) || val.startsWith(QStringLiteral("https://")))) {
            printer->webUrl = val;
        } else if (key == QStringLiteral("color-supported")) {
            printer->options.supportsColor = (val.compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0);
        } else if (key == QStringLiteral("print-color-mode-default")) {
            printer->options.colorMode = val.contains(QStringLiteral("mono"), Qt::CaseInsensitive)
                                             ? QStringLiteral("mono")
                                             : QStringLiteral("color");
        } else if (key == QStringLiteral("sides-supported")) {
            printer->options.supportsDuplex = val.contains(QStringLiteral("two-sided"), Qt::CaseInsensitive);
        } else if (key == QStringLiteral("sides-default")) {
            if (val.contains(QStringLiteral("short-edge"), Qt::CaseInsensitive))
                printer->options.duplex = QStringLiteral("short-edge");
            else if (val.contains(QStringLiteral("long-edge"), Qt::CaseInsensitive))
                printer->options.duplex = QStringLiteral("long-edge");
            else
                printer->options.duplex = QStringLiteral("none");
        } else if (key == QStringLiteral("print-quality-default")) {
            if (val.contains(QStringLiteral("draft"), Qt::CaseInsensitive) || val == QStringLiteral("3"))
                printer->options.quality = QStringLiteral("draft");
            else if (val.contains(QStringLiteral("high"), Qt::CaseInsensitive) || val == QStringLiteral("5"))
                printer->options.quality = QStringLiteral("high");
            else
                printer->options.quality = QStringLiteral("normal");
        } else if (key == QStringLiteral("printer-state-reasons")) {
            for (const QString &reason : val.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                const QString r = reason.trimmed().toLower();
                if (r.contains(QStringLiteral("sleeping")) && printer->state == QStringLiteral("idle"))
                    printer->state = QStringLiteral("sleeping");
                const QString friendly = friendlyStateReason(r);
                if (!friendly.isEmpty()) {
                    printer->stateReason = friendly;
                    printer->hasAlert = true;
                    if (r.contains(QStringLiteral("jam")) || r.contains(QStringLiteral("empty"))
                        || r.contains(QStringLiteral("open"))) {
                        if (printer->state != QStringLiteral("offline"))
                            printer->state = QStringLiteral("error");
                    }
                    break;
                }
            }
        } else if (key == QStringLiteral("printer-state-message") && !val.isEmpty() && printer->stateMessage.isEmpty()) {
            printer->stateMessage = val;
        }
    }

    // Prefer media-default when media-ready only has CUPS synthetic defaults, else take first friendly ready size.
    const QString defaultFriendly = friendlyMediaName(mediaDefault);
    if (!defaultFriendly.isEmpty()) {
        printer->options.paperSize = defaultFriendly;
        printer->loadedPaper = defaultFriendly;
    }
    if (!mediaReady.isEmpty() && printer->loadedPaper.isEmpty()) {
        for (const QString &tok : mediaReady.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            const QString friendly = friendlyMediaName(tok);
            if (!friendly.isEmpty()) {
                printer->loadedPaper = friendly;
                break;
            }
        }
    }

    if (!markerNames.isEmpty() && !markerLevels.isEmpty()) {
        QList<TonerSupply> supplies;
        const qsizetype count = std::min(markerNames.size(), markerLevels.size());
        for (qsizetype i = 0; i < count; ++i) {
            bool ok = false;
            int level = markerLevels[i].trimmed().toInt(&ok);
            if (!ok || level < 0)
                continue;
            level = std::clamp(level, 0, 100);
            TonerSupply s;
            s.name = markerNames[i].trimmed().left(48);
            const QString rawColor = i < markerColors.size() ? markerColors[i] : QString();
            const QString rawType = i < markerTypes.size() ? markerTypes[i] : QString();
            s.colorHex = sanitizeColorHex(rawColor, s.name);
            s.type = normalizeSupplyType(rawType, s.name);
            s.level = level;
            s.isLow = (level <= 15);
            supplies.append(s);
        }
        if (!supplies.isEmpty()) {
            printer->supplies = supplies;
            printer->suppliesUpdated = QDateTime::currentDateTime();
        }
    }
}

QList<PrintJob> CupsPrinterService::parseIppJobs(const QString &ipptoolOutput, const QString &printerName,
                                                 bool completed) {
    QList<PrintJob> jobs;
    if (ipptoolOutput.isEmpty())
        return jobs;

    static const QRegularExpression attrRe(QStringLiteral("^\\s*([a-z0-9-]+)\\s+\\([^)]+\\)\\s*=\\s*(.*)$"));

    PrintJob current;
    bool inJob = false;
    auto flush = [&]() {
        if (!inJob || current.id.isEmpty())
            return;
        if (current.title.isEmpty())
            current.title = current.id;
        current.fileType = inferFileType(current.title);
        current.completed = completed;
        jobs.append(current);
        current = PrintJob{};
        inJob = false;
    };

    for (const QString &line : ipptoolOutput.split(QLatin1Char('\n'))) {
        const auto m = attrRe.match(line);
        if (!m.hasMatch())
            continue;
        const QString key = m.captured(1).trimmed();
        const QString val = m.captured(2).trimmed();

        if (key == QStringLiteral("job-id")) {
            flush();
            inJob = true;
            current.printer = printerName;
            current.id = QStringLiteral("%1-%2").arg(printerName, val);
            current.state = completed ? QStringLiteral("completed") : QStringLiteral("waiting");
        } else if (!inJob) {
            continue;
        } else if (key == QStringLiteral("job-name")) {
            current.title = val.left(80);
        } else if (key == QStringLiteral("job-originating-user-name")) {
            current.owner = val;
        } else if (key == QStringLiteral("job-k-octets")) {
            current.sizeBytes = val.toLongLong() * 1024;
        } else if (key == QStringLiteral("job-impressions-completed")) {
            current.pagesCompleted = val.toInt();
        } else if (key == QStringLiteral("job-impressions") || key == QStringLiteral("job-media-sheets")) {
            if (current.totalPages <= 0)
                current.totalPages = val.toInt();
        } else if (key == QStringLiteral("job-state")) {
            const QString s = val.toLower();
            if (s.contains(QStringLiteral("processing")) || s == QStringLiteral("5"))
                current.state = QStringLiteral("printing");
            else if (s.contains(QStringLiteral("held")) || s == QStringLiteral("4"))
                current.state = QStringLiteral("held");
            else if (s.contains(QStringLiteral("pending")) || s == QStringLiteral("3"))
                current.state = QStringLiteral("waiting");
            else if (s.contains(QStringLiteral("canceled")) || s == QStringLiteral("7"))
                current.state = QStringLiteral("cancelled");
            else if (s.contains(QStringLiteral("aborted")) || s == QStringLiteral("8"))
                current.state = QStringLiteral("aborted");
            else if (s.contains(QStringLiteral("completed")) || s == QStringLiteral("9"))
                current.state = QStringLiteral("completed");
        } else if (key == QStringLiteral("time-at-completed") || key == QStringLiteral("time-at-creation")) {
            bool ok = false;
            const qint64 epoch = val.toLongLong(&ok);
            if (ok && epoch > 0)
                current.submitted = QDateTime::fromSecsSinceEpoch(epoch).toString(QStringLiteral("HH:mm"));
        }
    }
    flush();

    if (completed) {
        std::reverse(jobs.begin(), jobs.end());
        if (jobs.size() > 15)
            jobs = jobs.mid(0, 15);
    }
    return jobs;
}

QByteArray CupsPrinterService::buildColorTestPostScript(const QString &printerName) {
    QString safeName = printerName;
    safeName.replace(QLatin1Char('('), QLatin1Char('['));
    safeName.replace(QLatin1Char(')'), QLatin1Char(']'));
    safeName.replace(QLatin1Char('\\'), QLatin1Char('/'));

    QString ps = QStringLiteral(
        "%!PS-Adobe-3.0\n"
        "%%Title: Spool CMYK Color Calibration Page\n"
        "%%BoundingBox: 0 0 595 842\n"
        "%%Pages: 1\n"
        "%%EndComments\n"
        "%%Page: 1 1\n"
        "/Helvetica-Bold findfont 22 scalefont setfont\n"
        "54 776 moveto (Spool CMYK Color Test Page) show\n"
        "/Helvetica findfont 11 scalefont setfont\n"
        "54 756 moveto (Printer: ")
        + safeName
        + QStringLiteral(
            ") show\n"
            "0.8 setlinewidth 54 744 moveto 541 744 lineto stroke\n"
            "/drawramp {\n"
            "  /label exch def /y exch def /k exch def /yel exch def /mag exch def /cya exch def\n"
            "  0 0 0 1 setcmykcolor\n"
            "  /Helvetica-Bold findfont 11 scalefont setfont\n"
            "  54 y 14 add moveto label show\n"
            "  0 1 9 {\n"
            "    /i exch def\n"
            "    /f i 1 add 10 div def\n"
            "    cya f mul mag f mul yel f mul k f mul setcmykcolor\n"
            "    130 i 41 mul add y 38 36 rectfill\n"
            "    0 0 0 0.35 setcmykcolor\n"
            "    130 i 41 mul add y 38 36 rectstroke\n"
            "  } for\n"
            "} def\n"
            "1 0 0 0 676 (Cyan) drawramp\n"
            "0 1 0 0 624 (Magenta) drawramp\n"
            "0 0 1 0 572 (Yellow) drawramp\n"
            "0 0 0 1 520 (Black) drawramp\n"
            "1 1 0 0 448 (Blue C+M) drawramp\n"
            "0 1 1 0 396 (Red M+Y) drawramp\n"
            "1 0 1 0 344 (Green C+Y) drawramp\n"
            "% Registration crosshairs\n"
            "0 0 0 1 setcmykcolor 0.5 setlinewidth\n"
            "[ [100 240] [297 240] [495 240] ] {\n"
            "  aload pop /cy exch def /cx exch def\n"
            "  newpath cx cy 24 0 360 arc stroke\n"
            "  cx 32 sub cy moveto cx 32 add cy lineto stroke\n"
            "  cx cy 32 sub moveto cx cy 32 add lineto stroke\n"
            "} forall\n"
            "/Helvetica findfont 9 scalefont setfont\n"
            "54 140 moveto (Check each 10% to 100% step for smooth density, streaks, or color misalignment.) show\n"
            "showpage\n"
            "%%EOF\n");
    return ps.toUtf8();
}

QList<PrinterInfo> CupsPrinterService::parseLpstatStatus(const QString &output, const QString &ppdDir) {
    QHash<QString, PrinterInfo> map;
    QStringList order;
    QString defaultPrinter;
    QString currentPrinter;

    static const QRegularExpression idleRe("^printer\\s+(\\S+)\\s+is idle\\.");
    static const QRegularExpression printingRe("^printer\\s+(\\S+)\\s+now printing\\s+(.+?)\\.");
    static const QRegularExpression disabledRe("^printer\\s+(\\S+)\\s+disabled since\\s+(.+)$");
    static const QRegularExpression defaultRe("^system default destination:\\s+(\\S+)");
    static const QRegularExpression deviceRe("^device for\\s+([^:]+):\\s+(.+)$");

    auto ensure = [&](const QString &name) -> PrinterInfo & {
        if (!map.contains(name)) {
            PrinterInfo info;
            info.name = name;
            info.state = QStringLiteral("idle");
            map.insert(name, info);
            order.append(name);
        }
        return map[name];
    };

    const QStringList lines = output.split(QLatin1Char('\n'));
    for (const QString &rawLine : lines) {
        const QString trimmed = rawLine.trimmed();
        if (trimmed.isEmpty())
            continue;

        if (rawLine.startsWith(QLatin1Char('\t')) || rawLine.startsWith(QStringLiteral("        "))) {
            if (!currentPrinter.isEmpty() && map.contains(currentPrinter)) {
                PrinterInfo &info = map[currentPrinter];
                if (info.stateMessage.isEmpty())
                    info.stateMessage = trimmed;
                else
                    info.stateMessage += QStringLiteral(" ") + trimmed;
            }
            continue;
        }

        currentPrinter.clear();
        if (const auto m = idleRe.match(trimmed); m.hasMatch()) {
            PrinterInfo &info = ensure(m.captured(1));
            info.state = QStringLiteral("idle");
            info.enabled = true;
            currentPrinter = info.name;
        } else if (const auto m = printingRe.match(trimmed); m.hasMatch()) {
            PrinterInfo &info = ensure(m.captured(1));
            info.state = QStringLiteral("printing");
            info.enabled = true;
            info.stateMessage = m.captured(2);
            currentPrinter = info.name;
        } else if (const auto m = disabledRe.match(trimmed); m.hasMatch()) {
            PrinterInfo &info = ensure(m.captured(1));
            info.state = QStringLiteral("paused");
            info.enabled = false;
            currentPrinter = info.name;
        } else if (const auto m = defaultRe.match(trimmed); m.hasMatch()) {
            defaultPrinter = m.captured(1);
        } else if (const auto m = deviceRe.match(trimmed); m.hasMatch()) {
            PrinterInfo &info = ensure(m.captured(1).trimmed());
            info.uri = m.captured(2).trimmed();
        }
    }

    QList<PrinterInfo> result;
    result.reserve(order.size());
    for (const QString &name : order) {
        PrinterInfo info = map.value(name);
        info.displayName = friendlyPrinterName(info.name);
        info.isDefault = (!defaultPrinter.isEmpty() && info.name == defaultPrinter);
        if (!ppdDir.isEmpty())
            info.model = readPpdNickName(ppdDir + QLatin1Char('/') + info.name + QStringLiteral(".ppd"));
        const QString lowerMsg = info.stateMessage.toLower();
        if (lowerMsg.contains(QStringLiteral("unplugged")) || lowerMsg.contains(QStringLiteral("turned off"))) {
            info.stateReason = info.stateMessage;
            info.hasAlert = true;
        }
        info.webUrl = deriveWebUrl(info);
        result.append(info);
    }
    return result;
}

QList<PrintJob> CupsPrinterService::parseLpstatJobs(const QString &output) {
    QList<PrintJob> jobs;
    static const QRegularExpression jobRe("^(\\S+-\\d+)\\s+(\\S+)\\s+(\\d+)\\s+(.+)$");
    for (const QString &line : output.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const auto m = jobRe.match(line.trimmed());
        if (!m.hasMatch())
            continue;
        PrintJob job;
        job.id = m.captured(1);
        const qsizetype dash = job.id.lastIndexOf(QLatin1Char('-'));
        job.printer = dash > 0 ? job.id.left(dash) : job.id;
        job.title = job.id;
        job.owner = m.captured(2);
        job.sizeBytes = m.captured(3).toLongLong();
        job.submitted = m.captured(4).trimmed();
        job.fileType = QStringLiteral("doc");
        jobs.append(job);
    }
    return jobs;
}

QList<DriverInfo> CupsPrinterService::parseLpinfoDrivers(const QString &output) {
    QList<DriverInfo> drivers;
    for (const QString &raw : output.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const QString line = raw.trimmed();
        const qsizetype space = line.indexOf(QLatin1Char(' '));
        if (space <= 0)
            continue;
        DriverInfo info;
        info.ppd = line.left(space).trimmed();
        info.description = line.mid(space + 1).trimmed();
        if (!info.ppd.isEmpty() && !info.description.isEmpty())
            drivers.append(info);
    }
    return drivers;
}

QList<DetectedDevice> CupsPrinterService::parseDriverlessOutput(const QString &output) {
    QList<DetectedDevice> devices;
    for (const QString &raw : output.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const QString uri = raw.trimmed();
        if (!uri.startsWith(QStringLiteral("ipp://")) && !uri.startsWith(QStringLiteral("ipps://")))
            continue;
        QUrl url(uri);
        QString label = url.host();
        if (label.endsWith(QStringLiteral(".local")))
            label.chop(6);
        if (label.isEmpty())
            label = uri;
        DetectedDevice dev;
        dev.uri = uri;
        dev.displayName = label;
        dev.transport = QStringLiteral("network");
        dev.suggestedName = sanitizeQueueName(label);
        devices.append(dev);
    }
    return devices;
}

QList<DetectedDevice> CupsPrinterService::scanUsbPrinters(const QString &sysfsUsbPath) {
    QList<DetectedDevice> devices;
    QDir root(sysfsUsbPath);
    if (!root.exists())
        return devices;

    const QStringList entries = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &entry : entries) {
        if (entry.contains(QLatin1Char(':')))
            continue;
        const QString devDir = root.filePath(entry);
        if (!QFileInfo::exists(devDir + QStringLiteral("/idVendor")))
            continue;

        bool hasPrinterInterface = false;
        const QStringList ifaceEntries = QDir(devDir).entryList({entry + QStringLiteral(":*")}, QDir::Dirs);
        for (const QString &iface : ifaceEntries) {
            if (readTrimmedFile(devDir + QLatin1Char('/') + iface + QStringLiteral("/bInterfaceClass"))
                == QStringLiteral("07")) {
                hasPrinterInterface = true;
                break;
            }
        }
        if (!hasPrinterInterface)
            continue;

        const QString vid = readTrimmedFile(devDir + QStringLiteral("/idVendor"));
        const QString pid = readTrimmedFile(devDir + QStringLiteral("/idProduct"));
        const QString manufacturer = readTrimmedFile(devDir + QStringLiteral("/manufacturer"));
        const QString product = readTrimmedFile(devDir + QStringLiteral("/product"));
        const QString serial = readTrimmedFile(devDir + QStringLiteral("/serial"));

        DetectedDevice dev;
        dev.manufacturer = manufacturer;
        dev.product = product;
        dev.serial = serial;
        dev.transport = QStringLiteral("usb");

        if (!manufacturer.isEmpty() && !product.isEmpty()) {
            dev.displayName = product.startsWith(manufacturer, Qt::CaseInsensitive)
                                  ? product
                                  : manufacturer + QLatin1Char(' ') + product;
        } else if (!product.isEmpty()) {
            dev.displayName = product;
        } else if (!manufacturer.isEmpty()) {
            dev.displayName = manufacturer + QStringLiteral(" USB Printer");
        } else {
            dev.displayName = QStringLiteral("USB Printer (%1:%2)").arg(vid, pid);
        }

        dev.uri = buildUsbUri(manufacturer, product, serial);
        dev.suggestedName = sanitizeQueueName(dev.displayName);
        devices.append(dev);
    }
    return devices;
}

QList<DriverInfo> CupsPrinterService::rankDrivers(const QList<DriverInfo> &drivers, const QString &deviceHint,
                                                  const QString &filterText) {
    const QString filter = filterText.trimmed().toLower();
    const QStringList filterTokens = filter.split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
    const QStringList hintTokens =
        deviceHint.trimmed().toLower().split(QRegularExpression("[^a-z0-9]+"), Qt::SkipEmptyParts);

    struct Scored {
        DriverInfo info;
        int score;
    };
    QList<Scored> scored;
    scored.reserve(drivers.size());

    for (const DriverInfo &drv : drivers) {
        const QString hay = (drv.description + QLatin1Char(' ') + drv.ppd).toLower();
        bool matchesFilter = true;
        for (const QString &tok : filterTokens) {
            if (!hay.contains(tok)) {
                matchesFilter = false;
                break;
            }
        }
        if (!matchesFilter)
            continue;

        int score = 0;
        for (const QString &tok : hintTokens) {
            if (tok.size() >= 2 && hay.contains(tok))
                score += (tok.size() >= 4 ? 35 : 15);
        }
        if (drv.ppd == QStringLiteral("everywhere"))
            score += 24;
        else if (drv.ppd.contains(QStringLiteral("generpcl")) || drv.ppd.contains(QStringLiteral("pxlcolor")))
            score += 22;
        else if (drv.ppd.contains(QStringLiteral("generic.ppd")) || drv.ppd.contains(QStringLiteral("Generic-PDF")))
            score += 20;
        else if (drv.ppd.contains(QStringLiteral("pwgrast")))
            score += 18;
        else if (drv.ppd == QStringLiteral("raw"))
            score -= 10;

        scored.append({drv, score});
    }

    std::stable_sort(scored.begin(), scored.end(), [](const Scored &a, const Scored &b) {
        if (a.score != b.score)
            return a.score > b.score;
        return a.info.description.compare(b.info.description, Qt::CaseInsensitive) < 0;
    });

    QList<DriverInfo> result;
    result.reserve(scored.size());
    for (const Scored &s : scored)
        result.append(s.info);
    return result;
}

void CupsPrinterService::probeNetworkReachability(const QString &host, int port,
                                                  std::function<void(bool reachable)> done) {
    auto *sock = new QTcpSocket(this);
    auto *timer = new QTimer(sock);
    timer->setSingleShot(true);
    auto finished = std::make_shared<bool>(false);

    auto finish = [sock, timer, finished, done](bool ok) {
        if (*finished)
            return;
        *finished = true;
        timer->stop();
        sock->abort();
        sock->deleteLater();
        done(ok);
    };

    connect(timer, &QTimer::timeout, this, [finish]() { finish(false); });
    connect(sock, &QTcpSocket::connected, this, [finish]() { finish(true); });
    connect(sock, &QTcpSocket::errorOccurred, this, [finish](QAbstractSocket::SocketError) { finish(false); });

    timer->start(1800);
    sock->connectToHost(host, static_cast<quint16>(port));
}

void CupsPrinterService::enrichPrinterAsync(PrinterInfo *printer, std::function<void()> done) {
    const QString ipptool = QStandardPaths::findExecutable(QStringLiteral("ipptool"));
    const QString attrTest = QStringLiteral("/usr/share/cups/ipptool/get-printer-attributes.test");
    const bool canIpp = !ipptool.isEmpty() && QFileInfo::exists(attrTest);

    int port = 631;
    const QString uriHost = extractNetworkHost(printer->uri, &port);
    const bool isNetwork = !uriHost.isEmpty() && uriHost != QStringLiteral("localhost")
                        && uriHost != QStringLiteral("127.0.0.1");
    const QString snmpTarget = !printer->snmpHost.trimmed().isEmpty() ? printer->snmpHost.trimmed()
                                                                      : (isNetwork ? uriHost : QString());

    auto remaining = std::make_shared<int>(1);
    auto stepDone = [remaining, done]() {
        if (--(*remaining) == 0)
            done();
    };

    if (canIpp) {
        (*remaining)++;
        const QString cupsUri = QStringLiteral("ipp://localhost/printers/%1")
                                    .arg(QString::fromUtf8(QUrl::toPercentEncoding(printer->name)));
        runProcessAsync(this, ipptool, {QStringLiteral("-tv"), cupsUri, attrTest}, {},
                        [this, printer, isNetwork, snmpTarget, ipptool, attrTest, stepDone](
                            int code, QProcess::ExitStatus status, const QString &out, const QString &,
                            QProcess::ProcessError, bool started) {
                            if (started && status == QProcess::NormalExit && code == 0)
                                applyIppPrinterAttributes(out, printer);

                            // Query direct IPP or SNMP Printer-MIB for live toner levels
                            // (including USB printers that have a Wi-Fi IP configured).
                            if (!snmpTarget.isEmpty() && printer->supplies.isEmpty()) {
                                const bool directIpp = isNetwork
                                                    && (printer->uri.startsWith(QStringLiteral("ipp://"))
                                                        || printer->uri.startsWith(QStringLiteral("ipps://")));
                                if (directIpp) {
                                    runProcessAsync(
                                        this, ipptool, {QStringLiteral("-T"), QStringLiteral("2"), QStringLiteral("-tv"),
                                                        printer->uri, attrTest},
                                        {},
                                        [this, printer, snmpTarget, stepDone](int c2, QProcess::ExitStatus s2,
                                                                              const QString &o2, const QString &,
                                                                              QProcess::ProcessError, bool st2) {
                                            if (st2 && s2 == QProcess::NormalExit && c2 == 0)
                                                applyIppPrinterAttributes(o2, printer);
                                            if (printer->supplies.isEmpty()) {
                                                m_snmp->queryPrinterSupplies(
                                                    snmpTarget, [printer, stepDone](const QList<SnmpSupplyReading> &readings) {
                                                        for (const SnmpSupplyReading &r : readings) {
                                                            const int pct =
                                                                r.maxCapacity > 0
                                                                    ? std::clamp((r.level * 100) / r.maxCapacity, 0, 100)
                                                                    : std::clamp(r.level, 0, 100);
                                                            TonerSupply ts;
                                                            ts.name = r.description.left(48);
                                                            ts.colorHex = SnmpClient::inferColorHexFromName(ts.name);
                                                            ts.type = SnmpClient::inferSupplyTypeFromName(ts.name);
                                                            ts.level = pct;
                                                            ts.isLow = (pct <= 15);
                                                            printer->supplies.append(ts);
                                                        }
                                                        if (!printer->supplies.isEmpty())
                                                            printer->suppliesUpdated = QDateTime::currentDateTime();
                                                        stepDone();
                                                    });
                                            } else {
                                                stepDone();
                                            }
                                        },
                                        3000);
                                    return;
                                }
                                m_snmp->queryPrinterSupplies(
                                    snmpTarget, [printer, stepDone](const QList<SnmpSupplyReading> &readings) {
                                        for (const SnmpSupplyReading &r : readings) {
                                            const int pct =
                                                r.maxCapacity > 0
                                                    ? std::clamp((r.level * 100) / r.maxCapacity, 0, 100)
                                                    : std::clamp(r.level, 0, 100);
                                            TonerSupply ts;
                                            ts.name = r.description.left(48);
                                            ts.colorHex = SnmpClient::inferColorHexFromName(ts.name);
                                            ts.type = SnmpClient::inferSupplyTypeFromName(ts.name);
                                            ts.level = pct;
                                            ts.isLow = (pct <= 15);
                                            printer->supplies.append(ts);
                                        }
                                        if (!printer->supplies.isEmpty())
                                            printer->suppliesUpdated = QDateTime::currentDateTime();
                                        stepDone();
                                    });
                                return;
                            }
                            stepDone();
                        },
                        5000);
    }

    if (isNetwork) {
        (*remaining)++;
        probeNetworkReachability(uriHost, port, [printer, stepDone](bool reachable) {
            if (!reachable) {
                printer->state = QStringLiteral("offline");
                printer->hasAlert = true;
                if (printer->stateReason.isEmpty())
                    printer->stateReason = tr("Printer unreachable or offline");
            }
            stepDone();
        });
    }

    stepDone();
}

void CupsPrinterService::fetchSnapshot(SnapshotCallback callback) {
    auto state = std::make_shared<Snapshot>();
    state->detectedDevices = scanUsbPrinters(m_sysfsUsbPath);

    const QString lpstat = QStandardPaths::findExecutable(QStringLiteral("lpstat"));
    if (lpstat.isEmpty()) {
        state->cupsAvailable = false;
        state->cupsError = tr("CUPS command-line tools (lpstat) are not installed.");
        callback(*state);
        return;
    }

    auto remaining = std::make_shared<int>(2);
    auto afterBasic = [this, state, remaining, callback] {
        if (--(*remaining) != 0)
            return;

        if (!state->cupsAvailable || state->printers.isEmpty()) {
            callback(*state);
            return;
        }

        // Fast USB unplug detection, live USB IEEE 1284 toner status, and saved SNMP Wi-Fi host injection.
        for (PrinterInfo &p : state->printers) {
            p.snmpHost = m_snmpHosts.value(p.name);
            if (p.uri.startsWith(QStringLiteral("usb://"), Qt::CaseInsensitive)) {
                if (!isUsbPrinterConnected(p, state->detectedDevices)) {
                    p.state = QStringLiteral("offline");
                    p.hasAlert = true;
                    if (p.stateReason.isEmpty())
                        p.stateReason = tr("Unplugged or turned off");
                } else {
                    const QList<TonerSupply> usbSupplies = readUsbPrinterSupplies(p, m_usbDevDir);
                    if (!usbSupplies.isEmpty()) {
                        p.supplies = usbSupplies;
                        p.suppliesUpdated = QDateTime::currentDateTime();
                    }
                }
            }
            p.webUrl = deriveWebUrl(p);
        }

        const QString ipptool = QStandardPaths::findExecutable(QStringLiteral("ipptool"));
        const QString jobsTest = QStringLiteral("/usr/share/cups/ipptool/get-jobs.test");
        const QString completedTest = QStringLiteral("/usr/share/cups/ipptool/get-completed-jobs.test");
        const QString lpoptions = QStandardPaths::findExecutable(QStringLiteral("lpoptions"));

        auto enrichLeft = std::make_shared<int>(1);
        auto finishAll = [state, enrichLeft, callback]() {
            if (--(*enrichLeft) == 0)
                callback(*state);
        };

        // Discover network eSCL scanners and match them to printers by host.
        (*enrichLeft)++;
        m_scanner->discoverScanners([state, finishAll](const QList<EsclScannerEndpoint> &scanners) {
            for (PrinterInfo &p : state->printers) {
                const QString host = extractNetworkHost(p.uri, nullptr).toLower();
                for (const EsclScannerEndpoint &sc : scanners) {
                    if ((!host.isEmpty() && sc.hostName.toLower() == host)
                        || sc.displayName.contains(p.name, Qt::CaseInsensitive)) {
                        p.scanner = sc;
                        break;
                    }
                }
            }
            finishAll();
        });

        for (int i = 0; i < state->printers.size(); ++i) {
            (*enrichLeft)++;
            enrichPrinterAsync(&state->printers[i], [state, i, lpoptions, finishAll, this]() {
                if (state->printers[i].model.isEmpty() && !lpoptions.isEmpty()) {
                    const QString name = state->printers[i].name;
                    runProcessAsync(
                        this, lpoptions, {QStringLiteral("-p"), name}, {},
                        [state, i, finishAll](int code, QProcess::ExitStatus status, const QString &out,
                                              const QString &, QProcess::ProcessError, bool started) {
                            if (started && status == QProcess::NormalExit && code == 0) {
                                const QString model = parseLpoptionsModel(out);
                                if (!model.isEmpty())
                                    state->printers[i].model = model;
                            }
                            finishAll();
                        },
                        4000);
                } else {
                    finishAll();
                }
            });

            // Fetch rich active & completed jobs with real document names and page progress via ipptool.
            if (!ipptool.isEmpty() && QFileInfo::exists(jobsTest)) {
                const QString printerName = state->printers[i].name;
                const QString cupsUri = QStringLiteral("ipp://localhost/printers/%1")
                                            .arg(QString::fromUtf8(QUrl::toPercentEncoding(printerName)));
                (*enrichLeft)++;
                runProcessAsync(
                    this, ipptool, {QStringLiteral("-tv"), cupsUri, jobsTest}, {},
                    [state, printerName, finishAll](int code, QProcess::ExitStatus status, const QString &out,
                                                    const QString &, QProcess::ProcessError, bool started) {
                        if (started && status == QProcess::NormalExit && code == 0) {
                            const QList<PrintJob> rich = parseIppJobs(out, printerName, false);
                            if (!rich.isEmpty()) {
                                state->jobs.removeIf([&](const PrintJob &j) { return j.printer == printerName; });
                                state->jobs.append(rich);
                            }
                        }
                        finishAll();
                    },
                    4000);
            }

            if (!ipptool.isEmpty() && QFileInfo::exists(completedTest)) {
                const QString printerName = state->printers[i].name;
                const QString cupsUri = QStringLiteral("ipp://localhost/printers/%1")
                                            .arg(QString::fromUtf8(QUrl::toPercentEncoding(printerName)));
                (*enrichLeft)++;
                runProcessAsync(
                    this, ipptool, {QStringLiteral("-tv"), cupsUri, completedTest}, {},
                    [state, printerName, finishAll](int code, QProcess::ExitStatus status, const QString &out,
                                                    const QString &, QProcess::ProcessError, bool started) {
                        if (started && status == QProcess::NormalExit && code == 0) {
                            state->completedJobs.append(parseIppJobs(out, printerName, true));
                        }
                        finishAll();
                    },
                    4000);
            }
        }

        finishAll();
    };

    runProcessAsync(this, lpstat, {QStringLiteral("-p"), QStringLiteral("-d"), QStringLiteral("-v")}, {},
                    [this, state, afterBasic](int code, QProcess::ExitStatus, const QString &out, const QString &err,
                                              QProcess::ProcessError, bool started) {
                        if (!started) {
                            state->cupsAvailable = false;
                            state->cupsError = err;
                        } else if (code != 0 && isCupsUnavailableError(err)) {
                            state->cupsAvailable = false;
                            state->cupsError = err.trimmed();
                        } else {
                            state->printers = parseLpstatStatus(out, m_ppdDir);
                        }
                        afterBasic();
                    });

    runProcessAsync(this, lpstat, {QStringLiteral("-W"), QStringLiteral("not-completed"), QStringLiteral("-o")}, {},
                    [state, afterBasic](int, QProcess::ExitStatus, const QString &out, const QString &,
                                        QProcess::ProcessError, bool started) {
                        if (started)
                            state->jobs = parseLpstatJobs(out);
                        afterBasic();
                    });
}

void CupsPrinterService::fetchDrivers(DriversCallback callback) {
    const QString lpinfo = QStandardPaths::findExecutable(QStringLiteral("lpinfo"));
    if (lpinfo.isEmpty()) {
        callback(false, {}, tr("CUPS driver tool (lpinfo) is not installed."));
        return;
    }
    runProcessAsync(this, lpinfo, {QStringLiteral("-m")}, {},
                    [callback](int code, QProcess::ExitStatus status, const QString &out, const QString &err,
                               QProcess::ProcessError, bool started) {
                        if (!started || status != QProcess::NormalExit || code != 0) {
                            callback(false, {},
                                     err.trimmed().isEmpty() ? tr("Could not list CUPS drivers.") : err.trimmed());
                            return;
                        }
                        callback(true, parseLpinfoDrivers(out), {});
                    });
}

void CupsPrinterService::scanNetworkAndCupsDevices(DevicesCallback callback) {
    const QString driverless = QStandardPaths::findExecutable(QStringLiteral("driverless"));
    QList<DetectedDevice> usbDevices = scanUsbPrinters(m_sysfsUsbPath);
    if (driverless.isEmpty()) {
        callback(true, usbDevices, {});
        return;
    }

    runProcessAsync(this, driverless, {}, {},
                    [usbDevices, callback](int code, QProcess::ExitStatus status, const QString &out,
                                           const QString &err, QProcess::ProcessError, bool started) {
                        QList<DetectedDevice> combined = usbDevices;
                        if (started && status == QProcess::NormalExit && code == 0) {
                            const QList<DetectedDevice> net = parseDriverlessOutput(out);
                            for (const DetectedDevice &d : net) {
                                const bool exists = std::any_of(combined.begin(), combined.end(),
                                                                [&](const DetectedDevice &e) { return e.uri == d.uri; });
                                if (!exists)
                                    combined.append(d);
                            }
                            callback(true, combined, {});
                        } else {
                            callback(true, combined, err.trimmed());
                        }
                    });
}

void CupsPrinterService::callCupsPkHelper(
    const QString &method, const QVariantList &args,
    std::function<void(bool serviceAvailable, bool ok, const QString &error)> callback) {
    QDBusConnection bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        callback(false, false, tr("Could not connect to the system D-Bus."));
        return;
    }

    QDBusMessage msg =
        QDBusMessage::createMethodCall(kCupsHelperService, kCupsHelperPath, kCupsHelperInterface, method);
    msg.setArguments(args);

    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(msg, 60000), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [watcher, callback] {
        QDBusPendingReply<QString> reply = *watcher;
        watcher->deleteLater();
        if (reply.isError()) {
            const QDBusError err = reply.error();
            const bool unavailable = err.type() == QDBusError::ServiceUnknown
                                  || err.name().contains(QStringLiteral("ServiceUnknown"))
                                  || err.name().contains(QStringLiteral("NameHasNoOwner"));
            callback(!unavailable, false, err.message());
            return;
        }
        const QString cupsErr = reply.value().trimmed();
        callback(true, cupsErr.isEmpty(), cupsErr);
    });
}

void CupsPrinterService::runPkexecLpadmin(const QStringList &args, ActionCallback callback) {
    const QString pkexec = QStandardPaths::findExecutable(QStringLiteral("pkexec"));
    const QString lpadmin = QStandardPaths::findExecutable(QStringLiteral("lpadmin"));
    if (pkexec.isEmpty() || lpadmin.isEmpty()) {
        callback(false, tr("Administrator tool (pkexec or lpadmin) is not installed."));
        return;
    }
    QStringList fullArgs{lpadmin};
    fullArgs.append(args);
    runProcessAsync(
        this, pkexec, fullArgs, {},
        [callback](int code, QProcess::ExitStatus status, const QString &, const QString &err,
                   QProcess::ProcessError, bool started) {
            if (!started || status != QProcess::NormalExit || code != 0) {
                const QString msg = err.trimmed();
                callback(false, msg.isEmpty() ? tr("Administrator authorization was cancelled or failed.") : msg);
                return;
            }
            callback(true, {});
        },
        60000);
}

void CupsPrinterService::addPrinter(const QString &name, const QString &uri, const QString &driverPpd,
                                    const QString &localPpdPath, const QString &description, bool makeDefault,
                                    ActionCallback callback) {
    auto locker = std::make_shared<QEventLoopLocker>();
    const bool useFile = !localPpdPath.trimmed().isEmpty();
    const QString method = useFile ? QStringLiteral("PrinterAddWithPpdFile") : QStringLiteral("PrinterAdd");
    const QString ppdArg = useFile ? localPpdPath.trimmed() : driverPpd.trimmed();
    const QString desc = description.trimmed().isEmpty() ? name : description.trimmed();

    callCupsPkHelper(
        method, {name, uri, ppdArg, desc, QString()},
        [this, locker, name, uri, ppdArg, useFile, desc, makeDefault, callback](bool available, bool ok,
                                                                                const QString &err) {
            if (!available) {
                QStringList args{QStringLiteral("-p"), name, QStringLiteral("-v"), uri,
                                 useFile ? QStringLiteral("-P") : QStringLiteral("-m"), ppdArg,
                                 QStringLiteral("-D"), desc, QStringLiteral("-E")};
                runPkexecLpadmin(args, [this, locker, name, makeDefault, callback](bool pOk, const QString &pErr) {
                    if (!pOk || !makeDefault) {
                        callback(pOk, pErr);
                        return;
                    }
                    runPkexecLpadmin({QStringLiteral("-d"), name},
                                     [locker, callback](bool dOk, const QString &dErr) { callback(dOk, dErr); });
                });
                return;
            }
            if (!ok) {
                callback(false, err);
                return;
            }

            callCupsPkHelper(QStringLiteral("PrinterSetEnabled"), {name, true},
                             [this, locker, name, makeDefault, callback](bool, bool, const QString &) {
                                 callCupsPkHelper(
                                     QStringLiteral("PrinterSetAcceptJobs"), {name, true, QString()},
                                     [this, locker, name, makeDefault, callback](bool, bool, const QString &) {
                                         if (!makeDefault) {
                                             callback(true, {});
                                             return;
                                         }
                                         callCupsPkHelper(
                                             QStringLiteral("PrinterSetDefault"), {name},
                                             [locker, callback](bool, bool dOk, const QString &dErr) {
                                                 callback(dOk, dErr);
                                             });
                                     });
                             });
        });
}

void CupsPrinterService::removePrinter(const QString &name, ActionCallback callback) {
    auto locker = std::make_shared<QEventLoopLocker>();
    callCupsPkHelper(QStringLiteral("PrinterDelete"), {name},
                     [this, locker, name, callback](bool available, bool ok, const QString &err) {
                         if (!available) {
                             runPkexecLpadmin({QStringLiteral("-x"), name},
                                              [locker, callback](bool pOk, const QString &pErr) { callback(pOk, pErr); });
                             return;
                         }
                         callback(ok, err);
                     });
}

void CupsPrinterService::setDefaultPrinter(const QString &name, ActionCallback callback) {
    auto locker = std::make_shared<QEventLoopLocker>();
    callCupsPkHelper(QStringLiteral("PrinterSetDefault"), {name},
                     [this, locker, name, callback](bool available, bool ok, const QString &err) {
                         if (!available) {
                             runPkexecLpadmin({QStringLiteral("-d"), name},
                                              [locker, callback](bool pOk, const QString &pErr) { callback(pOk, pErr); });
                             return;
                         }
                         callback(ok, err);
                     });
}

void CupsPrinterService::setPrinterEnabled(const QString &name, bool enabled, ActionCallback callback) {
    auto locker = std::make_shared<QEventLoopLocker>();
    callCupsPkHelper(
        QStringLiteral("PrinterSetEnabled"), {name, enabled},
        [this, locker, name, enabled, callback](bool available, bool ok, const QString &err) {
            if (!available) {
                const QString tool = QStandardPaths::findExecutable(enabled ? QStringLiteral("cupsenable")
                                                                            : QStringLiteral("cupsdisable"));
                const QString pkexec = QStandardPaths::findExecutable(QStringLiteral("pkexec"));
                if (tool.isEmpty() || pkexec.isEmpty()) {
                    callback(false, err);
                    return;
                }
                runProcessAsync(
                    this, pkexec, {tool, name}, {},
                    [locker, callback](int code, QProcess::ExitStatus status, const QString &, const QString &pErr,
                                       QProcess::ProcessError, bool started) {
                        callback(started && status == QProcess::NormalExit && code == 0, pErr.trimmed());
                    },
                    60000);
                return;
            }
            callback(ok, err);
        });
}

void CupsPrinterService::printTestPage(const QString &name, ActionCallback callback) {
    auto locker = std::make_shared<QEventLoopLocker>();
    const QString lp = QStandardPaths::findExecutable(QStringLiteral("lp"));
    if (lp.isEmpty()) {
        callback(false, tr("The lp printing tool is not installed."));
        return;
    }

    QString testFile;
    for (const QString &candidate : {QStringLiteral("/usr/share/cups/data/default-testpage.pdf"),
                                     QStringLiteral("/usr/share/cups/data/testprint")}) {
        if (QFileInfo::exists(candidate)) {
            testFile = candidate;
            break;
        }
    }

    QStringList args{QStringLiteral("-d"), name, QStringLiteral("-t"), QStringLiteral("Spool Test Page")};
    QByteArray stdinFallback;
    if (!testFile.isEmpty())
        args.append(testFile);
    else
        stdinFallback = "Spool Test Page\n\nPrinter: " + name.toUtf8() + "\nCUPS printing works.\n";

    runProcessAsync(this, lp, args, stdinFallback,
                    [locker, callback](int code, QProcess::ExitStatus status, const QString &, const QString &err,
                                       QProcess::ProcessError, bool started) {
                        if (!started || status != QProcess::NormalExit || code != 0) {
                            callback(false, err.trimmed().isEmpty() ? tr("Could not submit the test page.") : err.trimmed());
                            return;
                        }
                        callback(true, {});
                    });
}

void CupsPrinterService::printColorTestPage(const QString &name, ActionCallback callback) {
    auto locker = std::make_shared<QEventLoopLocker>();
    const QString lp = QStandardPaths::findExecutable(QStringLiteral("lp"));
    if (lp.isEmpty()) {
        callback(false, tr("The lp printing tool is not installed."));
        return;
    }

    const QStringList args{QStringLiteral("-d"), name, QStringLiteral("-t"), QStringLiteral("Spool CMYK Color Test"),
                           QStringLiteral("-o"), QStringLiteral("print-color-mode=color")};
    runProcessAsync(this, lp, args, buildColorTestPostScript(name),
                    [locker, callback](int code, QProcess::ExitStatus status, const QString &, const QString &err,
                                       QProcess::ProcessError, bool started) {
                        if (!started || status != QProcess::NormalExit || code != 0) {
                            callback(false, err.trimmed().isEmpty() ? tr("Could not submit the color test page.")
                                                                    : err.trimmed());
                            return;
                        }
                        callback(true, {});
                    });
}

void CupsPrinterService::printFile(const PrintFileRequest &request, ActionCallback callback) {
    auto locker = std::make_shared<QEventLoopLocker>();
    const QString lp = QStandardPaths::findExecutable(QStringLiteral("lp"));
    if (lp.isEmpty()) {
        callback(false, tr("The lp printing tool is not installed."));
        return;
    }
    if (!QFileInfo::exists(request.filePath)) {
        callback(false, tr("The selected file could not be found."));
        return;
    }

    QStringList args{QStringLiteral("-d"), request.printerName,
                     QStringLiteral("-n"), QString::number(std::clamp(request.copies, 1, 99)),
                     QStringLiteral("-t"), QFileInfo(request.filePath).fileName()};

    if (request.colorMode == QStringLiteral("mono")) {
        args << QStringLiteral("-o") << QStringLiteral("print-color-mode=monochrome");
    } else {
        args << QStringLiteral("-o") << QStringLiteral("print-color-mode=color");
    }

    if (request.duplex == QStringLiteral("long-edge"))
        args << QStringLiteral("-o") << QStringLiteral("sides=two-sided-long-edge");
    else if (request.duplex == QStringLiteral("short-edge"))
        args << QStringLiteral("-o") << QStringLiteral("sides=two-sided-short-edge");
    else
        args << QStringLiteral("-o") << QStringLiteral("sides=one-sided");

    if (!request.paperSize.isEmpty())
        args << QStringLiteral("-o") << (QStringLiteral("media=") + normalizePaperKeywordToCupsOption(request.paperSize));

    if (!request.pageRange.trimmed().isEmpty())
        args << QStringLiteral("-P") << request.pageRange.trimmed();

    args << QStringLiteral("--") << request.filePath;

    runProcessAsync(this, lp, args, {},
                    [locker, callback](int code, QProcess::ExitStatus status, const QString &, const QString &err,
                                       QProcess::ProcessError, bool started) {
                        if (!started || status != QProcess::NormalExit || code != 0) {
                            callback(false, err.trimmed().isEmpty() ? tr("Could not submit the file to print.")
                                                                    : err.trimmed());
                            return;
                        }
                        callback(true, {});
                    });
}

void CupsPrinterService::cancelJob(const QString &jobId, ActionCallback callback) {
    auto locker = std::make_shared<QEventLoopLocker>();
    const QString cancel = QStandardPaths::findExecutable(QStringLiteral("cancel"));
    if (cancel.isEmpty()) {
        callback(false, tr("The cancel printing tool is not installed."));
        return;
    }
    runProcessAsync(this, cancel, {jobId}, {},
                    [locker, callback](int code, QProcess::ExitStatus status, const QString &, const QString &err,
                                       QProcess::ProcessError, bool started) {
                        if (!started || status != QProcess::NormalExit || code != 0) {
                            callback(false,
                                     err.trimmed().isEmpty() ? tr("Could not cancel the print job.") : err.trimmed());
                            return;
                        }
                        callback(true, {});
                    });
}

void CupsPrinterService::cancelAllJobs(const QString &printerName, ActionCallback callback) {
    auto locker = std::make_shared<QEventLoopLocker>();
    const QString cancel = QStandardPaths::findExecutable(QStringLiteral("cancel"));
    if (cancel.isEmpty()) {
        callback(false, tr("The cancel printing tool is not installed."));
        return;
    }
    runProcessAsync(this, cancel, {QStringLiteral("-a"), printerName}, {},
                    [locker, callback](int code, QProcess::ExitStatus status, const QString &, const QString &err,
                                       QProcess::ProcessError, bool started) {
                        if (!started || status != QProcess::NormalExit || code != 0) {
                            callback(false,
                                     err.trimmed().isEmpty() ? tr("Could not cancel print jobs.") : err.trimmed());
                            return;
                        }
                        callback(true, {});
                    });
}

void CupsPrinterService::holdJob(const QString &jobId, ActionCallback callback) {
    auto locker = std::make_shared<QEventLoopLocker>();
    const QString lp = QStandardPaths::findExecutable(QStringLiteral("lp"));
    if (lp.isEmpty()) {
        callback(false, tr("The lp printing tool is not installed."));
        return;
    }
    runProcessAsync(this, lp, {QStringLiteral("-i"), numericJobId(jobId), QStringLiteral("-H"), QStringLiteral("hold")},
                    {},
                    [locker, callback](int code, QProcess::ExitStatus status, const QString &, const QString &err,
                                       QProcess::ProcessError, bool started) {
                        if (!started || status != QProcess::NormalExit || code != 0) {
                            callback(false, err.trimmed().isEmpty() ? tr("Could not hold the print job.") : err.trimmed());
                            return;
                        }
                        callback(true, {});
                    });
}

void CupsPrinterService::releaseJob(const QString &jobId, ActionCallback callback) {
    auto locker = std::make_shared<QEventLoopLocker>();
    const QString lp = QStandardPaths::findExecutable(QStringLiteral("lp"));
    if (lp.isEmpty()) {
        callback(false, tr("The lp printing tool is not installed."));
        return;
    }
    runProcessAsync(
        this, lp, {QStringLiteral("-i"), numericJobId(jobId), QStringLiteral("-H"), QStringLiteral("resume")}, {},
        [locker, callback](int code, QProcess::ExitStatus status, const QString &, const QString &err,
                           QProcess::ProcessError, bool started) {
            if (!started || status != QProcess::NormalExit || code != 0) {
                callback(false, err.trimmed().isEmpty() ? tr("Could not resume the print job.") : err.trimmed());
                return;
            }
            callback(true, {});
        });
}

void CupsPrinterService::reprintJob(const QString &jobId, ActionCallback callback) {
    auto locker = std::make_shared<QEventLoopLocker>();
    const QString lp = QStandardPaths::findExecutable(QStringLiteral("lp"));
    if (lp.isEmpty()) {
        callback(false, tr("The lp printing tool is not installed."));
        return;
    }
    runProcessAsync(
        this, lp, {QStringLiteral("-i"), numericJobId(jobId), QStringLiteral("-H"), QStringLiteral("restart")}, {},
        [locker, callback](int code, QProcess::ExitStatus status, const QString &, const QString &err,
                           QProcess::ProcessError, bool started) {
            if (!started || status != QProcess::NormalExit || code != 0) {
                callback(false, err.trimmed().isEmpty() ? tr("Could not reprint the job.") : err.trimmed());
                return;
            }
            callback(true, {});
        });
}

void CupsPrinterService::savePrinterOptions(const QString &printerName, const PrinterOptions &options,
                                            ActionCallback callback) {
    auto locker = std::make_shared<QEventLoopLocker>();
    const QString lpoptions = QStandardPaths::findExecutable(QStringLiteral("lpoptions"));
    if (lpoptions.isEmpty()) {
        callback(false, tr("The lpoptions tool is not installed."));
        return;
    }

    QStringList args{QStringLiteral("-p"), printerName};
    args << QStringLiteral("-o")
         << (options.colorMode == QStringLiteral("mono") ? QStringLiteral("print-color-mode=monochrome")
                                                         : QStringLiteral("print-color-mode=color"));
    if (options.duplex == QStringLiteral("long-edge"))
        args << QStringLiteral("-o") << QStringLiteral("sides=two-sided-long-edge");
    else if (options.duplex == QStringLiteral("short-edge"))
        args << QStringLiteral("-o") << QStringLiteral("sides=two-sided-short-edge");
    else
        args << QStringLiteral("-o") << QStringLiteral("sides=one-sided");

    args << QStringLiteral("-o") << (QStringLiteral("media=") + normalizePaperKeywordToCupsOption(options.paperSize));

    QString qVal = QStringLiteral("4");
    if (options.quality == QStringLiteral("draft"))
        qVal = QStringLiteral("3");
    else if (options.quality == QStringLiteral("high"))
        qVal = QStringLiteral("5");
    args << QStringLiteral("-o") << (QStringLiteral("print-quality=") + qVal);

    runProcessAsync(this, lpoptions, args, {},
                    [locker, callback](int code, QProcess::ExitStatus status, const QString &, const QString &err,
                                       QProcess::ProcessError, bool started) {
                        if (!started || status != QProcess::NormalExit || code != 0) {
                            callback(false,
                                     err.trimmed().isEmpty() ? tr("Could not save printer defaults.") : err.trimmed());
                            return;
                        }
                        callback(true, {});
                    });
}

void CupsPrinterService::startScan(const EsclScanRequest &request, ScanProgressCallback onProgress,
                                   ScanFinishedCallback onFinished) {
    m_scanner->startScan(request, onProgress, onFinished);
}

void CupsPrinterService::cancelScan() {
    m_scanner->cancelScan();
}

// --- DemoPrinterService (rich made-up data for screenshots, activated via SPOOL_DEMO=1) ---

DemoPrinterService::DemoPrinterService(QObject *parent) : PrinterService(parent) {
    PrinterInfo desk;
    desk.name = QStringLiteral("Desk_Color_Laser");
    desk.displayName = QStringLiteral("Desk Color Laser");
    desk.uri = QStringLiteral("ipps://desk-laser.local:631/ipp/print");
    desk.model = QStringLiteral("Acme Color Laser C1660w MFP");
    desk.state = QStringLiteral("printing");
    desk.isDefault = true;
    desk.enabled = true;
    desk.loadedPaper = QStringLiteral("A4");
    desk.webUrl = QStringLiteral("http://desk-laser.local/");
    desk.suppliesUpdated = QDateTime::currentDateTime();
    desk.supplies = {
        {QStringLiteral("Black"), QStringLiteral("#D4D4D8"), 86, QStringLiteral("toner"), false},
        {QStringLiteral("Cyan"), QStringLiteral("#00BCD4"), 42, QStringLiteral("toner"), false},
        {QStringLiteral("Magenta"), QStringLiteral("#E91E63"), 14, QStringLiteral("toner"), true},
        {QStringLiteral("Yellow"), QStringLiteral("#FFD600"), 68, QStringLiteral("toner"), false},
        {QStringLiteral("Imaging Drum"), QStringLiteral("#9CA3AF"), 74, QStringLiteral("drum"), false},
        {QStringLiteral("Fuser Unit"), QStringLiteral("#9CA3AF"), 91, QStringLiteral("fuser"), false},
    };
    desk.options = {QStringLiteral("color"), QStringLiteral("long-edge"), QStringLiteral("A4"),
                    QStringLiteral("normal"), {QStringLiteral("A4"), QStringLiteral("Letter"), QStringLiteral("Legal")},
                    true, true};
    desk.scanner.available = true;
    desk.scanner.hostName = QStringLiteral("desk-laser.local");
    desk.scanner.displayName = QStringLiteral("Acme Color Laser C1660w MFP");
    desk.scanner.primaryUri = QStringLiteral("https://desk-laser.local:443/eSCL");
    desk.scanner.sources = {QStringLiteral("Auto"), QStringLiteral("Glass"), QStringLiteral("Feeder")};
    desk.scanner.colorModes = {QStringLiteral("Colour"), QStringLiteral("Grey"), QStringLiteral("B&W")};
    desk.scanner.resolutions = {100, 200, 300, 600};
    desk.scanner.pageSizes = {QStringLiteral("A4"), QStringLiteral("Letter"), QStringLiteral("Legal"),
                              QStringLiteral("Max")};
    desk.scanner.formats = {QStringLiteral("PDF"), QStringLiteral("JPEG")};

    PrinterInfo studio;
    studio.name = QStringLiteral("Studio_Mono");
    studio.displayName = QStringLiteral("Studio Mono");
    studio.uri = QStringLiteral("usb://Acme/Mono%20Laser%202400?serial=DEMO0099");
    studio.model = QStringLiteral("Generic PCL Laser Printer");
    studio.state = QStringLiteral("error");
    studio.stateReason = tr("Out of paper");
    studio.hasAlert = true;
    studio.isDefault = false;
    studio.enabled = true;
    studio.loadedPaper = QStringLiteral("Letter");
    studio.webUrl = QStringLiteral("http://localhost:631/printers/Studio_Mono");
    studio.suppliesUpdated = QDateTime::currentDateTime();
    studio.supplies = {
        {QStringLiteral("Black"), QStringLiteral("#D4D4D8"), 55, QStringLiteral("toner"), false},
    };
    studio.options = {QStringLiteral("mono"), QStringLiteral("none"), QStringLiteral("Letter"),
                      QStringLiteral("normal"), {QStringLiteral("A4"), QStringLiteral("Letter")}, false, false};

    m_printers = {desk, studio};

    m_detected = {
        {QStringLiteral("usb://Acme/Color%20Laser%201660?serial=DEMO0042"),
         QStringLiteral("Acme Color Laser 1660"), QStringLiteral("Acme"), QStringLiteral("Color Laser 1660"),
         QStringLiteral("DEMO0042"), QStringLiteral("usb"), QStringLiteral("Acme_Color_Laser_1660")},
    };

    m_jobs = {
        {QStringLiteral("Desk_Color_Laser-42"), QStringLiteral("Desk_Color_Laser"),
         QStringLiteral("Quarterly report.pdf"), QStringLiteral("alex"), 1482000, QStringLiteral("10:14"),
         QStringLiteral("printing"), 3, 8, false, QStringLiteral("pdf")},
        {QStringLiteral("Desk_Color_Laser-43"), QStringLiteral("Desk_Color_Laser"),
         QStringLiteral("Boarding pass.pdf"), QStringLiteral("alex"), 94200, QStringLiteral("10:15"),
         QStringLiteral("waiting"), 0, 1, false, QStringLiteral("pdf")},
    };

    m_completedJobs = {
        {QStringLiteral("Desk_Color_Laser-40"), QStringLiteral("Desk_Color_Laser"),
         QStringLiteral("Architecture diagram.png"), QStringLiteral("alex"), 612000, QStringLiteral("09:48"),
         QStringLiteral("completed"), 1, 1, true, QStringLiteral("image")},
        {QStringLiteral("Desk_Color_Laser-39"), QStringLiteral("Desk_Color_Laser"),
         QStringLiteral("Packing list.txt"), QStringLiteral("alex"), 12400, QStringLiteral("09:12"),
         QStringLiteral("completed"), 2, 2, true, QStringLiteral("text")},
    };

    m_drivers = {
        {QStringLiteral("everywhere"), QStringLiteral("IPP Everywhere")},
        {QStringLiteral("drv:///sample.drv/generpcl.ppd"), QStringLiteral("Generic PCL Laser Printer")},
        {QStringLiteral("drv:///sample.drv/generic.ppd"), QStringLiteral("Generic PostScript Printer")},
    };
}

void DemoPrinterService::fetchSnapshot(SnapshotCallback callback) {
    Snapshot snap;
    snap.cupsAvailable = true;
    snap.printers = m_printers;
    snap.detectedDevices = m_detected;
    snap.jobs = m_jobs;
    snap.completedJobs = m_completedJobs;
    callback(snap);
}

void DemoPrinterService::fetchDrivers(DriversCallback callback) {
    callback(true, m_drivers, {});
}

void DemoPrinterService::scanNetworkAndCupsDevices(DevicesCallback callback) {
    callback(true, m_detected, {});
}

void DemoPrinterService::addPrinter(const QString &name, const QString &uri, const QString &driverPpd,
                                    const QString &localPpdPath, const QString &, bool makeDefault,
                                    ActionCallback callback) {
    if (makeDefault) {
        for (auto &p : m_printers)
            p.isDefault = false;
    }
    PrinterInfo info;
    info.name = name;
    info.uri = uri;
    info.model = localPpdPath.isEmpty() ? driverPpd : QFileInfo(localPpdPath).fileName();
    info.state = QStringLiteral("idle");
    info.isDefault = makeDefault || m_printers.isEmpty();
    info.enabled = true;
    info.loadedPaper = QStringLiteral("A4");
    info.webUrl = CupsPrinterService::deriveWebUrl(info);
    m_printers.append(info);
    callback(true, {});
}

void DemoPrinterService::removePrinter(const QString &name, ActionCallback callback) {
    m_printers.removeIf([&](const PrinterInfo &p) { return p.name == name; });
    m_jobs.removeIf([&](const PrintJob &j) { return j.printer == name; });
    callback(true, {});
}

void DemoPrinterService::setDefaultPrinter(const QString &name, ActionCallback callback) {
    for (auto &p : m_printers)
        p.isDefault = (p.name == name);
    callback(true, {});
}

void DemoPrinterService::setPrinterEnabled(const QString &name, bool enabled, ActionCallback callback) {
    for (auto &p : m_printers) {
        if (p.name == name) {
            p.enabled = enabled;
            p.state = enabled ? QStringLiteral("idle") : QStringLiteral("paused");
        }
    }
    callback(true, {});
}

void DemoPrinterService::printTestPage(const QString &name, ActionCallback callback) {
    m_jobs.append({QStringLiteral("%1-%2").arg(name).arg(m_nextJob++), name, QStringLiteral("Spool Test Page"),
                   QStringLiteral("alex"), 24576, QStringLiteral("now"), QStringLiteral("waiting"), 0, 1, false,
                   QStringLiteral("pdf")});
    callback(true, {});
}

void DemoPrinterService::printColorTestPage(const QString &name, ActionCallback callback) {
    m_jobs.append({QStringLiteral("%1-%2").arg(name).arg(m_nextJob++), name, QStringLiteral("Spool CMYK Color Test"),
                   QStringLiteral("alex"), 36864, QStringLiteral("now"), QStringLiteral("waiting"), 0, 1, false,
                   QStringLiteral("pdf")});
    callback(true, {});
}

void DemoPrinterService::printFile(const PrintFileRequest &request, ActionCallback callback) {
    const QString title = QFileInfo(request.filePath).fileName();
    m_jobs.append({QStringLiteral("%1-%2").arg(request.printerName).arg(m_nextJob++), request.printerName,
                   title.isEmpty() ? request.filePath : title, QStringLiteral("alex"), 65536, QStringLiteral("now"),
                   QStringLiteral("waiting"), 0, 1, false, CupsPrinterService::inferFileType(title)});
    callback(true, {});
}

void DemoPrinterService::cancelJob(const QString &jobId, ActionCallback callback) {
    m_jobs.removeIf([&](const PrintJob &j) { return j.id == jobId; });
    callback(true, {});
}

void DemoPrinterService::cancelAllJobs(const QString &printerName, ActionCallback callback) {
    m_jobs.removeIf([&](const PrintJob &j) { return j.printer == printerName; });
    callback(true, {});
}

void DemoPrinterService::holdJob(const QString &jobId, ActionCallback callback) {
    for (auto &j : m_jobs) {
        if (j.id == jobId)
            j.state = QStringLiteral("held");
    }
    callback(true, {});
}

void DemoPrinterService::releaseJob(const QString &jobId, ActionCallback callback) {
    for (auto &j : m_jobs) {
        if (j.id == jobId)
            j.state = QStringLiteral("waiting");
    }
    callback(true, {});
}

void DemoPrinterService::reprintJob(const QString &jobId, ActionCallback callback) {
    for (const auto &j : m_completedJobs) {
        if (j.id == jobId) {
            PrintJob copy = j;
            copy.id = QStringLiteral("%1-%2").arg(j.printer).arg(m_nextJob++);
            copy.state = QStringLiteral("waiting");
            copy.completed = false;
            copy.pagesCompleted = 0;
            m_jobs.append(copy);
            break;
        }
    }
    callback(true, {});
}

void DemoPrinterService::savePrinterOptions(const QString &printerName, const PrinterOptions &options,
                                            ActionCallback callback) {
    for (auto &p : m_printers) {
        if (p.name == printerName) {
            p.options = options;
            p.loadedPaper = options.paperSize;
        }
    }
    callback(true, {});
}

void DemoPrinterService::setPrinterSnmpHost(const QString &printerName, const QString &host) {
    for (auto &p : m_printers) {
        if (p.name == printerName) {
            p.snmpHost = host.trimmed();
            p.webUrl = CupsPrinterService::deriveWebUrl(p);
        }
    }
}

void DemoPrinterService::startScan(const EsclScanRequest &request, ScanProgressCallback onProgress,
                                   ScanFinishedCallback onFinished) {
    m_scanCancelled = false;
    onProgress(1, tr("Scanning page %1…").arg(1));
    QTimer::singleShot(400, this, [this, request, onFinished]() {
        if (m_scanCancelled) {
            onFinished({false, true, {}, {}, 0, {}});
            return;
        }
        const QString dir = request.outputDir.isEmpty() ? EsclScanner::defaultScansDirectory() : request.outputDir;
        const QString ext = request.format == QStringLiteral("JPEG") ? QStringLiteral("jpg") : QStringLiteral("pdf");
        onFinished({true, false, dir + QStringLiteral("/Scan 2026-12-26 20-30-00.") + ext, dir, 1, {}});
    });
}

void DemoPrinterService::cancelScan() {
    m_scanCancelled = true;
}
