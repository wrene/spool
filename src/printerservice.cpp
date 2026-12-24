#include "printerservice.h"

#include <QDBusConnection>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDir>
#include <QEventLoopLocker>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <algorithm>
#include <memory>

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
                         callback) {
    auto *proc = new QProcess(parent);
    proc->setProcessEnvironment(cLocaleEnv());
    auto finished = std::make_shared<bool>(false);

    QObject::connect(proc, &QProcess::errorOccurred, parent, [proc, finished, callback](QProcess::ProcessError err) {
        if (*finished)
            return;
        if (err == QProcess::FailedToStart) {
            *finished = true;
            const QString errText = proc->errorString();
            proc->deleteLater();
            callback(-1, QProcess::CrashExit, {}, errText, err, false);
        }
    });

    QObject::connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), parent,
                     [proc, finished, callback](int code, QProcess::ExitStatus status) {
                         if (*finished)
                             return;
                         *finished = true;
                         const QString out = QString::fromUtf8(proc->readAllStandardOutput());
                         const QString err = QString::fromUtf8(proc->readAllStandardError());
                         proc->deleteLater();
                         callback(code, status, out, err, QProcess::UnknownError, true);
                     });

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

} // namespace

CupsPrinterService::CupsPrinterService(QObject *parent, const QString &sysfsUsbPath, const QString &ppdDir,
                                       const QString &usbDevDir)
    : PrinterService(parent), m_sysfsUsbPath(sysfsUsbPath), m_ppdDir(ppdDir), m_usbDevDir(usbDevDir) {
    setupWatchers();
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
    // CUPS prints printer-make-and-model='...' when the value contains spaces,
    // or printer-make-and-model=Value when it does not.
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
        info.isDefault = (!defaultPrinter.isEmpty() && info.name == defaultPrinter);
        if (!ppdDir.isEmpty())
            info.model = readPpdNickName(ppdDir + QLatin1Char('/') + info.name + QStringLiteral(".ppd"));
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
        job.owner = m.captured(2);
        job.sizeBytes = m.captured(3).toLongLong();
        job.submitted = m.captured(4).trimmed();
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
        // Interface directories contain ':'; we inspect parent device nodes.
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
        // Prefer standard general-purpose drivers ahead of niche label/dot-matrix ones.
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
    auto finishOne = [this, state, remaining, callback] {
        if (--(*remaining) != 0)
            return;

        // /etc/cups/ppd/*.ppd is typically 0640 root:cups; query CUPS via
        // lpoptions for any printer whose driver model was not readable directly.
        const QString lpoptions = QStandardPaths::findExecutable(QStringLiteral("lpoptions"));
        QList<int> missingModels;
        if (!lpoptions.isEmpty() && state->cupsAvailable) {
            for (int i = 0; i < state->printers.size(); ++i) {
                if (state->printers[i].model.isEmpty())
                    missingModels.append(i);
            }
        }
        if (missingModels.isEmpty()) {
            callback(*state);
            return;
        }

        auto optRemaining = std::make_shared<int>(missingModels.size());
        for (int idx : missingModels) {
            const QString name = state->printers[idx].name;
            runProcessAsync(this, lpoptions, {QStringLiteral("-p"), name}, {},
                            [state, idx, optRemaining, callback](int code, QProcess::ExitStatus status,
                                                                 const QString &out, const QString &,
                                                                 QProcess::ProcessError, bool started) {
                                if (started && status == QProcess::NormalExit && code == 0) {
                                    const QString model = parseLpoptionsModel(out);
                                    if (!model.isEmpty())
                                        state->printers[idx].model = model;
                                }
                                if (--(*optRemaining) == 0)
                                    callback(*state);
                            });
        }
    };

    runProcessAsync(this, lpstat, {QStringLiteral("-p"), QStringLiteral("-d"), QStringLiteral("-v")}, {},
                    [this, state, finishOne](int code, QProcess::ExitStatus, const QString &out, const QString &err,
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
                        finishOne();
                    });

    runProcessAsync(this, lpstat, {QStringLiteral("-W"), QStringLiteral("not-completed"), QStringLiteral("-o")}, {},
                    [state, finishOne](int, QProcess::ExitStatus, const QString &out, const QString &,
                                       QProcess::ProcessError, bool started) {
                        if (started)
                            state->jobs = parseLpstatJobs(out);
                        finishOne();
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
                            callback(false, {}, err.trimmed().isEmpty() ? tr("Could not list CUPS drivers.") : err.trimmed());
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
                            // Still return USB devices even if network discovery fails.
                            callback(true, combined, err.trimmed());
                        }
                    });
}

void CupsPrinterService::callCupsPkHelper(const QString &method, const QVariantList &args,
                                          std::function<void(bool serviceAvailable, bool ok, const QString &error)> callback) {
    QDBusConnection bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        callback(false, false, tr("Could not connect to the system D-Bus."));
        return;
    }

    QDBusMessage msg = QDBusMessage::createMethodCall(kCupsHelperService, kCupsHelperPath, kCupsHelperInterface, method);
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
    runProcessAsync(this, pkexec, fullArgs, {},
                    [callback](int code, QProcess::ExitStatus status, const QString &, const QString &err,
                               QProcess::ProcessError, bool started) {
                        if (!started || status != QProcess::NormalExit || code != 0) {
                            const QString msg = err.trimmed();
                            callback(false, msg.isEmpty() ? tr("Administrator authorization was cancelled or failed.") : msg);
                            return;
                        }
                        callback(true, {});
                    });
}

void CupsPrinterService::addPrinter(const QString &name, const QString &uri, const QString &driverPpd,
                                    const QString &localPpdPath, const QString &description, bool makeDefault,
                                    ActionCallback callback) {
    auto locker = std::make_shared<QEventLoopLocker>();
    const bool useFile = !localPpdPath.trimmed().isEmpty();
    const QString method = useFile ? QStringLiteral("PrinterAddWithPpdFile") : QStringLiteral("PrinterAdd");
    const QString ppdArg = useFile ? localPpdPath.trimmed() : driverPpd.trimmed();
    const QString desc = description.trimmed().isEmpty() ? name : description.trimmed();

    callCupsPkHelper(method, {name, uri, ppdArg, desc, QString()},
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

                         // Newly created CUPS queues start disabled and rejecting jobs until explicitly enabled.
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
    callCupsPkHelper(QStringLiteral("PrinterSetEnabled"), {name, enabled},
                     [this, locker, name, enabled, callback](bool available, bool ok, const QString &err) {
                         if (!available) {
                             const QString tool =
                                 QStandardPaths::findExecutable(enabled ? QStringLiteral("cupsenable")
                                                                        : QStringLiteral("cupsdisable"));
                             const QString pkexec = QStandardPaths::findExecutable(QStringLiteral("pkexec"));
                             if (tool.isEmpty() || pkexec.isEmpty()) {
                                 callback(false, err);
                                 return;
                             }
                             runProcessAsync(this, pkexec, {tool, name}, {},
                                             [locker, callback](int code, QProcess::ExitStatus status, const QString &,
                                                                const QString &pErr, QProcess::ProcessError, bool started) {
                                                 callback(started && status == QProcess::NormalExit && code == 0,
                                                          pErr.trimmed());
                                             });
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
                            callback(false, err.trimmed().isEmpty() ? tr("Could not cancel the print job.") : err.trimmed());
                            return;
                        }
                        callback(true, {});
                    });
}

// --- DemoPrinterService (made-up data for screenshots, activated via SPOOL_DEMO=1) ---

DemoPrinterService::DemoPrinterService(QObject *parent) : PrinterService(parent) {
    m_printers = {
        {QStringLiteral("Desk_Laser"), QStringLiteral("ipp://desk-laser.local:631/ipp/print"),
         QStringLiteral("Generic PCL Laser Printer"), QStringLiteral("idle"), {}, true, true},
    };
    m_detected = {
        {QStringLiteral("usb://Acme/Color%20Laser%201660?serial=DEMO0042"),
         QStringLiteral("Acme Color Laser 1660"), QStringLiteral("Acme"), QStringLiteral("Color Laser 1660"),
         QStringLiteral("DEMO0042"), QStringLiteral("usb"), QStringLiteral("Acme_Color_Laser_1660")},
    };
    m_jobs = {
        {QStringLiteral("Desk_Laser-41"), QStringLiteral("Desk_Laser"), QStringLiteral("alex"), 48120,
         QStringLiteral("10:14")},
    };
    m_drivers = {
        {QStringLiteral("everywhere"), QStringLiteral("IPP Everywhere")},
        {QStringLiteral("drv:///sample.drv/generpcl.ppd"), QStringLiteral("Generic PCL Laser Printer")},
        {QStringLiteral("drv:///sample.drv/generic.ppd"), QStringLiteral("Generic PostScript Printer")},
        {QStringLiteral("lsb/usr/cupsfilters/Generic-PDF_Printer-PDF.ppd"), QStringLiteral("Generic PDF Printer")},
        {QStringLiteral("lsb/usr/cupsfilters/pxlcolor.ppd"), QStringLiteral("HP Color LaserJet Series PCL 6 CUPS")},
    };
}

void DemoPrinterService::fetchSnapshot(SnapshotCallback callback) {
    Snapshot snap;
    snap.cupsAvailable = true;
    snap.printers = m_printers;
    snap.detectedDevices = m_detected;
    snap.jobs = m_jobs;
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
    PrintJob job;
    job.id = QStringLiteral("%1-%2").arg(name).arg(m_nextJob++);
    job.printer = name;
    job.owner = QStringLiteral("alex");
    job.sizeBytes = 14336;
    job.submitted = QStringLiteral("just now");
    m_jobs.append(job);
    callback(true, {});
}

void DemoPrinterService::cancelJob(const QString &jobId, ActionCallback callback) {
    m_jobs.removeIf([&](const PrintJob &j) { return j.id == jobId; });
    callback(true, {});
}
