#include "backend.h"
#include "portalfilepicker.h"

#include <QDesktopServices>
#include <QFileInfo>
#include <QUrl>
#include <algorithm>

namespace {

bool deviceMatchesPrinter(const DetectedDevice &dev, const PrinterInfo &printer) {
    if (printer.uri.isEmpty())
        return false;
    if (printer.uri.compare(dev.uri, Qt::CaseInsensitive) == 0)
        return true;
    if (!dev.serial.isEmpty()) {
        const QString encoded = QString::fromUtf8(QUrl::toPercentEncoding(dev.serial));
        if (printer.uri.contains(QStringLiteral("serial=") + dev.serial, Qt::CaseInsensitive)
            || printer.uri.contains(QStringLiteral("serial=") + encoded, Qt::CaseInsensitive))
            return true;
    }
    return false;
}

bool isImagePath(const QString &path) {
    const QString lower = path.toLower();
    return lower.endsWith(QStringLiteral(".png")) || lower.endsWith(QStringLiteral(".jpg"))
        || lower.endsWith(QStringLiteral(".jpeg")) || lower.endsWith(QStringLiteral(".webp"));
}

QVariantMap jobToVariant(const PrintJob &j) {
    QVariantMap map;
    map.insert(QStringLiteral("id"), j.id);
    map.insert(QStringLiteral("printer"), j.printer);
    map.insert(QStringLiteral("title"), j.title.isEmpty() ? j.id : j.title);
    map.insert(QStringLiteral("owner"), j.owner);
    map.insert(QStringLiteral("sizeBytes"), j.sizeBytes);
    map.insert(QStringLiteral("submitted"), j.submitted);
    map.insert(QStringLiteral("state"), j.state);
    map.insert(QStringLiteral("pagesCompleted"), j.pagesCompleted);
    map.insert(QStringLiteral("totalPages"), j.totalPages);
    map.insert(QStringLiteral("completed"), j.completed);
    map.insert(QStringLiteral("fileType"), j.fileType);
    return map;
}

QVariantMap supplyToVariant(const TonerSupply &s) {
    QVariantMap map;
    map.insert(QStringLiteral("name"), s.name);
    map.insert(QStringLiteral("colorHex"), s.colorHex);
    map.insert(QStringLiteral("level"), s.level);
    map.insert(QStringLiteral("type"), s.type);
    map.insert(QStringLiteral("isLow"), s.isLow);
    return map;
}

bool isPrimarySupplyType(const QString &type) {
    return type == QStringLiteral("toner") || type == QStringLiteral("ink");
}

} // namespace

Backend::Backend(PrinterService *service, FilePicker *filePicker, QObject *parent)
    : QObject(parent),
      m_service(service ? service : new CupsPrinterService(this)),
      m_filePicker(filePicker ? filePicker : new PortalFilePicker(this)) {
    connect(m_service, &PrinterService::hardwareChanged, this, &Backend::refresh);
    connect(m_filePicker, &FilePicker::filePicked, this, [this](const QString &path) {
        m_pickedPpdPath = path;
        emit pickedPpdChanged();
    });
    connect(m_filePicker, &FilePicker::printFilePicked, this, [this](const QString &path) {
        setPendingPrintFile(path);
        emit quickPrintRequested();
    });
    connect(m_filePicker, &FilePicker::failed, this, [this](const QString &message) {
        setStatus(StatusKind::RawError, message, true);
    });

    m_testConfirmTimer.setSingleShot(true);
    m_testConfirmTimer.setInterval(4000);
    connect(&m_testConfirmTimer, &QTimer::timeout, this, &Backend::resetTestPageConfirm);

    // Network toner/reachability freshness timer: only runs while the window is active.
    m_activeRefreshTimer.setInterval(30000);
    connect(&m_activeRefreshTimer, &QTimer::timeout, this, &Backend::refresh);

    refresh();
    loadDrivers();
}

QVariantMap Backend::selectedItem() const {
    if (m_selectedIndex < 0 || m_selectedIndex >= m_items.size())
        return {};
    return m_items.at(m_selectedIndex).toMap();
}

bool Backend::pendingPrintIsImage() const {
    return isImagePath(m_pendingPrintFile);
}

bool Backend::lastScanIsImage() const {
    return isImagePath(m_lastScanPath);
}

QString Backend::statusMessage() const {
    switch (m_statusKind) {
    case StatusKind::None:
        return {};
    case StatusKind::AddingPrinter:
        return tr("Setting up %1…").arg(m_statusArg);
    case StatusKind::PrinterAdded:
        return tr("%1 is ready to print.").arg(m_statusArg);
    case StatusKind::RemovingPrinter:
        return tr("Removing %1…").arg(m_statusArg);
    case StatusKind::PrinterRemoved:
        return tr("Removed %1.").arg(m_statusArg);
    case StatusKind::SettingDefault:
        return tr("Setting %1 as default…").arg(m_statusArg);
    case StatusKind::DefaultUpdated:
        return tr("%1 is now the default printer.").arg(m_statusArg);
    case StatusKind::TogglingPause:
        return tr("Updating %1…").arg(m_statusArg);
    case StatusKind::PrinterPaused:
        return tr("Paused %1.").arg(m_statusArg);
    case StatusKind::PrinterResumed:
        return tr("Resumed %1.").arg(m_statusArg);
    case StatusKind::SendingTestPage:
        return tr("Sending test page to %1…").arg(m_statusArg);
    case StatusKind::TestPageSent:
        return tr("Test page sent to %1.").arg(m_statusArg);
    case StatusKind::SendingColorTestPage:
        return tr("Sending CMYK color test to %1…").arg(m_statusArg);
    case StatusKind::ColorTestPageSent:
        return tr("CMYK color test sent to %1.").arg(m_statusArg);
    case StatusKind::SendingPrintFile:
        return tr("Sending %1 to printer…").arg(m_statusArg);
    case StatusKind::PrintFileSent:
        return tr("Queued %1 for printing.").arg(m_statusArg);
    case StatusKind::CancellingJob:
        return tr("Cancelling job %1…").arg(m_statusArg);
    case StatusKind::JobCancelled:
        return tr("Cancelled job %1.").arg(m_statusArg);
    case StatusKind::CancellingAllJobs:
        return tr("Cancelling all jobs on %1…").arg(m_statusArg);
    case StatusKind::AllJobsCancelled:
        return tr("Cancelled all jobs on %1.").arg(m_statusArg);
    case StatusKind::UpdatingJob:
        return tr("Updating job %1…").arg(m_statusArg);
    case StatusKind::JobHeld:
        return tr("Held job %1.").arg(m_statusArg);
    case StatusKind::JobResumed:
        return tr("Resumed job %1.").arg(m_statusArg);
    case StatusKind::JobReprinted:
        return tr("Reprinting %1.").arg(m_statusArg);
    case StatusKind::SavingOptions:
        return tr("Saving defaults for %1…").arg(m_statusArg);
    case StatusKind::OptionsSaved:
        return tr("Saved defaults for %1.").arg(m_statusArg);
    case StatusKind::SnmpHostUpdated:
        return tr("Updated network toner address for %1.").arg(m_statusArg);
    case StatusKind::ScanDone:
        return tr("Finished scanning for printers.");
    case StatusKind::DocumentScanned:
        return tr("Saved scan to %1.").arg(m_statusArg);
    case StatusKind::ScanCancelled:
        return tr("Scan cancelled.");
    case StatusKind::RawError:
        return m_statusArg;
    }
    return {};
}

void Backend::retranslate() {
    emit statusChanged();
    emit stateChanged();
}

void Backend::setBusy(bool busy) {
    if (m_busy == busy)
        return;
    m_busy = busy;
    emit busyChanged();
}

void Backend::setStatus(StatusKind kind, const QString &arg, bool isError) {
    m_statusKind = kind;
    m_statusArg = arg;
    m_statusIsError = isError;
    emit statusChanged();
}

void Backend::clearStatus() {
    setStatus(StatusKind::None);
}

QString Backend::sanitizeName(const QString &raw) const {
    return CupsPrinterService::sanitizeQueueName(raw);
}

void Backend::setNotificationsEnabled(bool enabled) {
    if (m_notifier.enabled() == enabled)
        return;
    m_notifier.setEnabled(enabled);
    emit settingsChanged();
}

void Backend::setNotifyJobNames(bool include) {
    if (m_notifier.notifyJobNames() == include)
        return;
    m_notifier.setNotifyJobNames(include);
    emit settingsChanged();
}

void Backend::setWindowActive(bool active) {
    if (m_windowActive == active)
        return;
    m_windowActive = active;
    if (m_windowActive)
        m_activeRefreshTimer.start();
    else
        m_activeRefreshTimer.stop();
    emit windowActiveChanged();
}

void Backend::refresh() {
    const QString keepId = selectedItem().value(QStringLiteral("id")).toString();
    m_service->fetchSnapshot([this, keepId](const Snapshot &snap) { applySnapshot(snap, keepId); });
    if (m_driversLoaded)
        loadDrivers(true);
}

void Backend::applySnapshot(const Snapshot &snap, const QString &preferId) {
    processSnapshotNotifications(snap);
    m_cupsAvailable = snap.cupsAvailable;
    m_cupsError = snap.cupsError;
    m_printers = snap.printers;
    m_detected = snap.detectedDevices;
    m_jobs = snap.jobs;
    m_completedJobs = snap.completedJobs;
    rebuildItems(preferId);
}

void Backend::processSnapshotNotifications(const Snapshot &snap) {
    QHash<QString, PrintJob> currentActive;
    for (const PrintJob &j : snap.jobs)
        currentActive.insert(j.id, j);

    if (m_hasBaselineSnapshot && m_notifier.enabled()) {
        // Detect jobs that finished or aborted since the previous snapshot.
        for (auto it = m_prevActiveJobs.constBegin(); it != m_prevActiveJobs.constEnd(); ++it) {
            if (currentActive.contains(it.key()))
                continue;
            const PrintJob &prev = it.value();
            const QString label = m_notifier.notifyJobNames() && !prev.title.isEmpty() ? prev.title : prev.printer;
            bool aborted = false;
            for (const PrintJob &c : snap.completedJobs) {
                if (c.id == prev.id) {
                    aborted = (c.state == QStringLiteral("aborted"));
                    break;
                }
            }
            if (aborted)
                m_notifier.notify(tr("Print job failed"), tr("%1 could not be printed.").arg(label), true);
            else
                m_notifier.notify(tr("Print job finished"), tr("Finished printing on %1.").arg(label), false);
        }

        // Detect new printer alerts, low toner, and jobs waiting on offline printers.
        for (const PrinterInfo &p : snap.printers) {
            const QString prevAlert = m_prevPrinterAlerts.value(p.name);
            if (p.hasAlert && !p.stateReason.isEmpty() && p.stateReason != prevAlert) {
                m_notifier.notify(p.name, p.stateReason, true);
            }
            for (const TonerSupply &s : p.supplies) {
                const QString key = QStringLiteral("low-toner:%1:%2").arg(p.name, s.name);
                if (s.isLow) {
                    m_notifier.notifyOnce(key, tr("Toner low"),
                                          tr("%1 on %2 is at %3%.").arg(s.name, p.name).arg(s.level), false);
                } else {
                    m_notifier.clearDedupKey(key);
                }
            }
            if (p.state == QStringLiteral("offline")) {
                for (const PrintJob &j : snap.jobs) {
                    if (j.printer == p.name) {
                        const QString key = QStringLiteral("offline-job:%1").arg(j.id);
                        m_notifier.notifyOnce(key, tr("Printer offline"),
                                              tr("A print job is waiting for %1.").arg(p.name), true);
                    }
                }
            }
        }
    }

    m_prevActiveJobs = currentActive;
    m_prevPrinterAlerts.clear();
    for (const PrinterInfo &p : snap.printers) {
        if (p.hasAlert && !p.stateReason.isEmpty())
            m_prevPrinterAlerts.insert(p.name, p.stateReason);
    }
    m_hasBaselineSnapshot = true;
}

void Backend::rebuildItems(const QString &preferId) {
    QVariantList list;

    for (const PrinterInfo &p : m_printers) {
        QVariantMap map;
        map.insert(QStringLiteral("kind"), QStringLiteral("printer"));
        map.insert(QStringLiteral("id"), p.name);
        const QString title = p.displayName.isEmpty() ? CupsPrinterService::friendlyPrinterName(p.name) : p.displayName;
        map.insert(QStringLiteral("title"), title);
        map.insert(QStringLiteral("subtitle"), p.model.isEmpty() ? p.uri : p.model);
        map.insert(QStringLiteral("model"), p.model);
        map.insert(QStringLiteral("uri"), p.uri);
        map.insert(QStringLiteral("snmpHost"), p.snmpHost);
        map.insert(QStringLiteral("state"), p.state);
        map.insert(QStringLiteral("stateMessage"), p.stateMessage);
        map.insert(QStringLiteral("stateReason"), p.stateReason);
        map.insert(QStringLiteral("hasAlert"), p.hasAlert);
        map.insert(QStringLiteral("isDefault"), p.isDefault);
        map.insert(QStringLiteral("enabled"), p.enabled);
        map.insert(QStringLiteral("loadedPaper"), p.loadedPaper);
        map.insert(QStringLiteral("webUrl"), p.webUrl);
        map.insert(QStringLiteral("transport"), p.uri.startsWith(QStringLiteral("usb://")) ? QStringLiteral("usb")
                                                                                            : QStringLiteral("network"));
        map.insert(QStringLiteral("hasScanner"), p.scanner.available);
        map.insert(QStringLiteral("suppliesFresh"), p.suppliesUpdated.isValid());

        int activeCount = 0;
        for (const PrintJob &j : m_jobs) {
            if (j.printer == p.name)
                ++activeCount;
        }
        map.insert(QStringLiteral("jobCount"), activeCount);

        QVariantList miniSupplies;
        for (const TonerSupply &s : p.supplies) {
            if (isPrimarySupplyType(s.type))
                miniSupplies.append(supplyToVariant(s));
        }
        map.insert(QStringLiteral("miniSupplies"), miniSupplies);

        list.append(map);
    }

    QVariantList allDetected;
    for (const DetectedDevice &d : m_detected) {
        QVariantMap dmap;
        dmap.insert(QStringLiteral("uri"), d.uri);
        dmap.insert(QStringLiteral("displayName"), d.displayName);
        dmap.insert(QStringLiteral("manufacturer"), d.manufacturer);
        dmap.insert(QStringLiteral("product"), d.product);
        dmap.insert(QStringLiteral("serial"), d.serial);
        dmap.insert(QStringLiteral("transport"), d.transport);
        dmap.insert(QStringLiteral("suggestedName"), d.suggestedName);
        allDetected.append(dmap);

        const bool alreadyConfigured = std::any_of(m_printers.begin(), m_printers.end(),
                                                   [&](const PrinterInfo &p) { return deviceMatchesPrinter(d, p); });
        if (alreadyConfigured)
            continue;

        QVariantMap map;
        map.insert(QStringLiteral("kind"), QStringLiteral("detected"));
        map.insert(QStringLiteral("id"), d.uri);
        map.insert(QStringLiteral("title"), d.displayName);
        map.insert(QStringLiteral("subtitle"), d.uri);
        map.insert(QStringLiteral("uri"), d.uri);
        map.insert(QStringLiteral("state"), QStringLiteral("unconfigured"));
        map.insert(QStringLiteral("stateMessage"), QString());
        map.insert(QStringLiteral("stateReason"), QString());
        map.insert(QStringLiteral("hasAlert"), false);
        map.insert(QStringLiteral("isDefault"), false);
        map.insert(QStringLiteral("enabled"), false);
        map.insert(QStringLiteral("loadedPaper"), QString());
        map.insert(QStringLiteral("webUrl"), QString());
        map.insert(QStringLiteral("manufacturer"), d.manufacturer);
        map.insert(QStringLiteral("product"), d.product);
        map.insert(QStringLiteral("serial"), d.serial);
        map.insert(QStringLiteral("transport"), d.transport);
        map.insert(QStringLiteral("suggestedName"), d.suggestedName);
        map.insert(QStringLiteral("hasScanner"), false);
        map.insert(QStringLiteral("jobCount"), 0);
        map.insert(QStringLiteral("miniSupplies"), QVariantList());
        list.append(map);
    }

    m_items = list;
    m_detectedList = allDetected;

    int nextIndex = -1;
    if (!m_items.isEmpty()) {
        nextIndex = 0;
        if (!preferId.isEmpty()) {
            for (int i = 0; i < m_items.size(); ++i) {
                if (m_items.at(i).toMap().value(QStringLiteral("id")).toString() == preferId) {
                    nextIndex = i;
                    break;
                }
            }
        }
    }

    m_selectedIndex = nextIndex;
    rebuildSelectedDetails();
    emit stateChanged();
    emit selectionChanged();
}

void Backend::rebuildSelectedDetails() {
    m_selectedJobs.clear();
    m_selectedCompletedJobs.clear();
    m_selectedPrimarySupplies.clear();
    m_selectedExtraSupplies.clear();
    m_selectedOptions.clear();
    m_selectedScanner.clear();

    const QVariantMap sel = selectedItem();
    if (sel.value(QStringLiteral("kind")).toString() != QStringLiteral("printer")) {
        m_selectedJobIndex = -1;
        emit jobSelectionChanged();
        return;
    }

    const QString name = sel.value(QStringLiteral("id")).toString();
    for (const PrintJob &j : m_jobs) {
        if (j.printer == name)
            m_selectedJobs.append(jobToVariant(j));
    }
    for (const PrintJob &j : m_completedJobs) {
        if (j.printer == name)
            m_selectedCompletedJobs.append(jobToVariant(j));
    }

    for (const PrinterInfo &p : m_printers) {
        if (p.name != name)
            continue;
        for (const TonerSupply &s : p.supplies) {
            if (isPrimarySupplyType(s.type))
                m_selectedPrimarySupplies.append(supplyToVariant(s));
            else
                m_selectedExtraSupplies.append(supplyToVariant(s));
        }

        m_selectedOptions.insert(QStringLiteral("colorMode"), p.options.colorMode);
        m_selectedOptions.insert(QStringLiteral("duplex"), p.options.duplex);
        m_selectedOptions.insert(QStringLiteral("paperSize"), p.options.paperSize);
        m_selectedOptions.insert(QStringLiteral("quality"), p.options.quality);
        m_selectedOptions.insert(QStringLiteral("supportedPaperSizes"), p.options.supportedPaperSizes);
        m_selectedOptions.insert(QStringLiteral("supportsColor"), p.options.supportsColor);
        m_selectedOptions.insert(QStringLiteral("supportsDuplex"), p.options.supportsDuplex);

        m_selectedScanner.insert(QStringLiteral("available"), p.scanner.available);
        m_selectedScanner.insert(QStringLiteral("primaryUri"), p.scanner.primaryUri);
        m_selectedScanner.insert(QStringLiteral("fallbackUri"), p.scanner.fallbackUri);
        m_selectedScanner.insert(QStringLiteral("sources"), p.scanner.sources);
        m_selectedScanner.insert(QStringLiteral("colorModes"), p.scanner.colorModes);
        QVariantList dpiList;
        for (int r : p.scanner.resolutions)
            dpiList.append(r);
        m_selectedScanner.insert(QStringLiteral("resolutions"), dpiList);
        m_selectedScanner.insert(QStringLiteral("pageSizes"), p.scanner.pageSizes);
        m_selectedScanner.insert(QStringLiteral("formats"), p.scanner.formats);
        break;
    }

    if (m_selectedJobs.isEmpty())
        m_selectedJobIndex = -1;
    else
        m_selectedJobIndex = std::clamp(m_selectedJobIndex < 0 ? 0 : m_selectedJobIndex, 0,
                                        static_cast<int>(m_selectedJobs.size()) - 1);
    emit jobSelectionChanged();
}

void Backend::selectIndex(int index) {
    if (m_items.isEmpty())
        index = -1;
    else
        index = std::clamp(index, 0, static_cast<int>(m_items.size()) - 1);

    if (index == m_selectedIndex)
        return;
    resetTestPageConfirm();
    m_selectedIndex = index;
    rebuildSelectedDetails();
    emit selectionChanged();
    emit stateChanged();
}

void Backend::selectPrevious() {
    if (m_selectedIndex > 0)
        selectIndex(m_selectedIndex - 1);
}

void Backend::selectNext() {
    if (m_selectedIndex + 1 < m_items.size())
        selectIndex(m_selectedIndex + 1);
}

void Backend::selectJobIndex(int index) {
    if (m_selectedJobs.isEmpty())
        index = -1;
    else
        index = std::clamp(index, 0, static_cast<int>(m_selectedJobs.size()) - 1);
    if (index == m_selectedJobIndex)
        return;
    m_selectedJobIndex = index;
    emit jobSelectionChanged();
}

void Backend::cancelSelectedJob() {
    if (m_selectedJobs.isEmpty())
        return;
    const int idx = std::clamp(m_selectedJobIndex < 0 ? 0 : m_selectedJobIndex, 0,
                               static_cast<int>(m_selectedJobs.size()) - 1);
    const QString id = m_selectedJobs.at(idx).toMap().value(QStringLiteral("id")).toString();
    if (!id.isEmpty())
        cancelJob(id);
}

void Backend::loadDrivers(bool force) {
    if (m_loadingDrivers)
        return;
    if (m_driversLoaded && !force) {
        rebuildFilteredDrivers();
        return;
    }
    m_loadingDrivers = true;
    emit driversChanged();
    m_service->fetchDrivers([this](bool ok, const QList<DriverInfo> &drivers, const QString &error) {
        m_loadingDrivers = false;
        if (!ok) {
            emit driversChanged();
            setStatus(StatusKind::RawError, error, true);
            return;
        }
        m_allDrivers = drivers;
        m_driversLoaded = true;
        rebuildFilteredDrivers();
    });
}

void Backend::scanDevices() {
    if (m_scanning)
        return;
    m_scanning = true;
    emit scanningChanged();

    const QString keepId = selectedItem().value(QStringLiteral("id")).toString();
    m_service->scanNetworkAndCupsDevices(
        [this, keepId](bool ok, const QList<DetectedDevice> &devices, const QString &error) {
            m_scanning = false;
            emit scanningChanged();
            if (!ok && !error.isEmpty()) {
                setStatus(StatusKind::RawError, error, true);
                return;
            }
            m_detected = devices;
            rebuildItems(keepId);
            setStatus(StatusKind::ScanDone);
        });
}

void Backend::setDriverFilter(const QString &filter) {
    if (m_driverFilter == filter)
        return;
    m_driverFilter = filter;
    rebuildFilteredDrivers();
}

void Backend::setDriverHint(const QString &hint) {
    if (m_driverHint == hint)
        return;
    m_driverHint = hint;
    rebuildFilteredDrivers();
}

void Backend::rebuildFilteredDrivers() {
    const QList<DriverInfo> ranked = CupsPrinterService::rankDrivers(m_allDrivers, m_driverHint, m_driverFilter);
    QVariantList list;
    list.reserve(ranked.size());
    for (const DriverInfo &drv : ranked) {
        QVariantMap map;
        map.insert(QStringLiteral("ppd"), drv.ppd);
        map.insert(QStringLiteral("description"), drv.description);
        list.append(map);
    }
    m_filteredDrivers = list;
    emit driversChanged();
}

void Backend::choosePpdFile(QWindow *parentWindow) {
    m_filePicker->openPpdFile(parentWindow, tr("Choose PPD driver file"));
}

void Backend::clearPickedPpd() {
    if (m_pickedPpdPath.isEmpty())
        return;
    m_pickedPpdPath.clear();
    emit pickedPpdChanged();
}

void Backend::choosePrintFile(QWindow *parentWindow) {
    m_filePicker->openPrintFile(parentWindow, tr("Choose file to print"));
}

void Backend::setPendingPrintFile(const QString &path) {
    if (m_pendingPrintFile == path)
        return;
    m_pendingPrintFile = path;
    emit pendingPrintFileChanged();
}

void Backend::acceptDroppedUrls(const QList<QUrl> &urls, int targetPrinterIndex) {
    if (targetPrinterIndex >= 0 && targetPrinterIndex < m_items.size())
        selectIndex(targetPrinterIndex);

    for (const QUrl &url : urls) {
        const QString local = url.isLocalFile() ? url.toLocalFile() : url.toString();
        if (!local.isEmpty() && QFileInfo::exists(local)) {
            setPendingPrintFile(local);
            emit quickPrintRequested();
            return;
        }
    }
    setStatus(StatusKind::RawError, tr("Drop a local PDF, image, or text file to print."), true);
}

void Backend::clearPendingPrintFile() {
    if (m_pendingPrintFile.isEmpty())
        return;
    m_pendingPrintFile.clear();
    emit pendingPrintFileChanged();
}

void Backend::addPrinter(const QString &name, const QString &uri, const QString &driverPpd,
                         const QString &localPpdPath, const QString &description, bool makeDefault) {
    if (m_busy)
        return;
    const QString cleanName = sanitizeName(name);
    const QString cleanUri = uri.trimmed();
    if (cleanUri.isEmpty()) {
        setStatus(StatusKind::RawError, tr("Enter a printer URI (for example usb:// or ipp://)."), true);
        return;
    }
    if (driverPpd.trimmed().isEmpty() && localPpdPath.trimmed().isEmpty()) {
        setStatus(StatusKind::RawError, tr("Choose a driver or a PPD file."), true);
        return;
    }

    setBusy(true);
    setStatus(StatusKind::AddingPrinter, cleanName);

    const bool defaultFlag = makeDefault || m_printers.isEmpty();
    m_service->addPrinter(cleanName, cleanUri, driverPpd.trimmed(), localPpdPath.trimmed(), description.trimmed(),
                          defaultFlag, [this, cleanName](bool ok, const QString &error) {
                              setBusy(false);
                              if (!ok) {
                                  setStatus(StatusKind::RawError,
                                            error.isEmpty() ? tr("Could not add printer.") : error, true);
                                  return;
                              }
                              clearPickedPpd();
                              setStatus(StatusKind::PrinterAdded, cleanName);
                              emit printerAdded(cleanName);
                              m_service->fetchSnapshot(
                                  [this, cleanName](const Snapshot &snap) { applySnapshot(snap, cleanName); });
                          });
}

void Backend::removeSelectedPrinter() {
    const QVariantMap sel = selectedItem();
    if (m_busy || sel.value(QStringLiteral("kind")).toString() != QStringLiteral("printer"))
        return;
    const QString name = sel.value(QStringLiteral("id")).toString();

    setBusy(true);
    setStatus(StatusKind::RemovingPrinter, name);
    m_service->removePrinter(name, [this, name](bool ok, const QString &error) {
        setBusy(false);
        if (!ok) {
            setStatus(StatusKind::RawError, error.isEmpty() ? tr("Could not remove printer.") : error, true);
            return;
        }
        setStatus(StatusKind::PrinterRemoved, name);
        refresh();
    });
}

void Backend::setSelectedAsDefault() {
    const QVariantMap sel = selectedItem();
    if (m_busy || sel.value(QStringLiteral("kind")).toString() != QStringLiteral("printer"))
        return;
    const QString name = sel.value(QStringLiteral("id")).toString();

    setBusy(true);
    setStatus(StatusKind::SettingDefault, name);
    m_service->setDefaultPrinter(name, [this, name](bool ok, const QString &error) {
        setBusy(false);
        if (!ok) {
            setStatus(StatusKind::RawError, error.isEmpty() ? tr("Could not set default printer.") : error, true);
            return;
        }
        setStatus(StatusKind::DefaultUpdated, name);
        refresh();
    });
}

void Backend::toggleSelectedEnabled() {
    const QVariantMap sel = selectedItem();
    if (m_busy || sel.value(QStringLiteral("kind")).toString() != QStringLiteral("printer"))
        return;
    const QString name = sel.value(QStringLiteral("id")).toString();
    const bool nextEnabled = !sel.value(QStringLiteral("enabled")).toBool();

    setBusy(true);
    setStatus(StatusKind::TogglingPause, name);
    m_service->setPrinterEnabled(name, nextEnabled, [this, name, nextEnabled](bool ok, const QString &error) {
        setBusy(false);
        if (!ok) {
            setStatus(StatusKind::RawError, error.isEmpty() ? tr("Could not update printer state.") : error, true);
            return;
        }
        setStatus(nextEnabled ? StatusKind::PrinterResumed : StatusKind::PrinterPaused, name);
        refresh();
    });
}

void Backend::requestTestPageForSelected() {
    const QVariantMap sel = selectedItem();
    if (m_busy || sel.value(QStringLiteral("kind")).toString() != QStringLiteral("printer")
        || !sel.value(QStringLiteral("enabled")).toBool())
        return;

    if (!m_confirmingTestPage) {
        m_confirmingTestPage = true;
        m_testConfirmTimer.start();
        emit confirmingTestPageChanged();
        return;
    }

    resetTestPageConfirm();
    printTestPageForSelected();
}

void Backend::resetTestPageConfirm() {
    if (!m_confirmingTestPage)
        return;
    m_testConfirmTimer.stop();
    m_confirmingTestPage = false;
    emit confirmingTestPageChanged();
}

void Backend::printTestPageForSelected() {
    const QVariantMap sel = selectedItem();
    if (m_busy || sel.value(QStringLiteral("kind")).toString() != QStringLiteral("printer"))
        return;
    const QString name = sel.value(QStringLiteral("id")).toString();
    resetTestPageConfirm();

    setBusy(true);
    setStatus(StatusKind::SendingTestPage, name);
    m_service->printTestPage(name, [this, name](bool ok, const QString &error) {
        setBusy(false);
        if (!ok) {
            setStatus(StatusKind::RawError, error.isEmpty() ? tr("Could not print test page.") : error, true);
            return;
        }
        setStatus(StatusKind::TestPageSent, name);
        refresh();
    });
}

void Backend::printColorTestPageForSelected() {
    const QVariantMap sel = selectedItem();
    if (m_busy || sel.value(QStringLiteral("kind")).toString() != QStringLiteral("printer"))
        return;
    const QString name = sel.value(QStringLiteral("id")).toString();
    resetTestPageConfirm();

    setBusy(true);
    setStatus(StatusKind::SendingColorTestPage, name);
    m_service->printColorTestPage(name, [this, name](bool ok, const QString &error) {
        setBusy(false);
        if (!ok) {
            setStatus(StatusKind::RawError, error.isEmpty() ? tr("Could not print color test page.") : error, true);
            return;
        }
        setStatus(StatusKind::ColorTestPageSent, name);
        refresh();
    });
}

void Backend::printPendingFile(int copies, const QString &colorMode, const QString &duplex, const QString &paperSize,
                               const QString &pageRange) {
    const QVariantMap sel = selectedItem();
    if (m_busy || sel.value(QStringLiteral("kind")).toString() != QStringLiteral("printer")
        || m_pendingPrintFile.isEmpty())
        return;

    const QString printerName = sel.value(QStringLiteral("id")).toString();
    const QString filePath = m_pendingPrintFile;
    const QString fileName = QFileInfo(filePath).fileName();

    PrintFileRequest req;
    req.printerName = printerName;
    req.filePath = filePath;
    req.copies = std::clamp(copies, 1, 99);
    req.colorMode = colorMode;
    req.duplex = duplex;
    req.paperSize = paperSize;
    req.pageRange = pageRange.trimmed();

    setBusy(true);
    setStatus(StatusKind::SendingPrintFile, fileName);
    m_service->printFile(req, [this, fileName](bool ok, const QString &error) {
        setBusy(false);
        if (!ok) {
            setStatus(StatusKind::RawError, error.isEmpty() ? tr("Could not print file.") : error, true);
            return;
        }
        clearPendingPrintFile();
        setStatus(StatusKind::PrintFileSent, fileName);
        refresh();
    });
}

void Backend::cancelJob(const QString &jobId) {
    if (m_busy || jobId.isEmpty())
        return;
    setBusy(true);
    setStatus(StatusKind::CancellingJob, jobId);
    m_service->cancelJob(jobId, [this, jobId](bool ok, const QString &error) {
        setBusy(false);
        if (!ok) {
            setStatus(StatusKind::RawError, error.isEmpty() ? tr("Could not cancel job.") : error, true);
            return;
        }
        setStatus(StatusKind::JobCancelled, jobId);
        refresh();
    });
}

void Backend::cancelAllJobsForSelected() {
    const QVariantMap sel = selectedItem();
    if (m_busy || sel.value(QStringLiteral("kind")).toString() != QStringLiteral("printer"))
        return;
    const QString name = sel.value(QStringLiteral("id")).toString();

    setBusy(true);
    setStatus(StatusKind::CancellingAllJobs, name);
    m_service->cancelAllJobs(name, [this, name](bool ok, const QString &error) {
        setBusy(false);
        if (!ok) {
            setStatus(StatusKind::RawError, error.isEmpty() ? tr("Could not cancel jobs.") : error, true);
            return;
        }
        setStatus(StatusKind::AllJobsCancelled, name);
        refresh();
    });
}

void Backend::holdJob(const QString &jobId) {
    if (m_busy || jobId.isEmpty())
        return;
    setBusy(true);
    setStatus(StatusKind::UpdatingJob, jobId);
    m_service->holdJob(jobId, [this, jobId](bool ok, const QString &error) {
        setBusy(false);
        if (!ok) {
            setStatus(StatusKind::RawError, error.isEmpty() ? tr("Could not hold job.") : error, true);
            return;
        }
        setStatus(StatusKind::JobHeld, jobId);
        refresh();
    });
}

void Backend::releaseJob(const QString &jobId) {
    if (m_busy || jobId.isEmpty())
        return;
    setBusy(true);
    setStatus(StatusKind::UpdatingJob, jobId);
    m_service->releaseJob(jobId, [this, jobId](bool ok, const QString &error) {
        setBusy(false);
        if (!ok) {
            setStatus(StatusKind::RawError, error.isEmpty() ? tr("Could not resume job.") : error, true);
            return;
        }
        setStatus(StatusKind::JobResumed, jobId);
        refresh();
    });
}

void Backend::reprintJob(const QString &jobId) {
    if (m_busy || jobId.isEmpty())
        return;
    setBusy(true);
    setStatus(StatusKind::UpdatingJob, jobId);
    m_service->reprintJob(jobId, [this, jobId](bool ok, const QString &error) {
        setBusy(false);
        if (!ok) {
            setStatus(StatusKind::RawError, error.isEmpty() ? tr("Could not reprint job.") : error, true);
            return;
        }
        setStatus(StatusKind::JobReprinted, jobId);
        refresh();
    });
}

void Backend::saveSelectedOptions(const QString &colorMode, const QString &duplex, const QString &paperSize,
                                  const QString &quality) {
    const QVariantMap sel = selectedItem();
    if (m_busy || sel.value(QStringLiteral("kind")).toString() != QStringLiteral("printer"))
        return;
    const QString name = sel.value(QStringLiteral("id")).toString();

    PrinterOptions opts;
    opts.colorMode = colorMode;
    opts.duplex = duplex;
    opts.paperSize = paperSize;
    opts.quality = quality;

    setBusy(true);
    setStatus(StatusKind::SavingOptions, name);
    m_service->savePrinterOptions(name, opts, [this, name](bool ok, const QString &error) {
        setBusy(false);
        if (!ok) {
            setStatus(StatusKind::RawError, error.isEmpty() ? tr("Could not save printer defaults.") : error, true);
            return;
        }
        setStatus(StatusKind::OptionsSaved, name);
        refresh();
    });
}

void Backend::setSelectedSnmpHost(const QString &host) {
    const QVariantMap sel = selectedItem();
    if (m_busy || sel.value(QStringLiteral("kind")).toString() != QStringLiteral("printer"))
        return;
    const QString name = sel.value(QStringLiteral("id")).toString();
    const QString title = sel.value(QStringLiteral("title")).toString();
    m_service->setPrinterSnmpHost(name, host.trimmed());
    setStatus(StatusKind::SnmpHostUpdated, title.isEmpty() ? name : title);
    refresh();
}

void Backend::openSelectedWebPage() {
    const QVariantMap sel = selectedItem();
    const QString urlStr = sel.value(QStringLiteral("webUrl")).toString().trimmed();
    if (urlStr.isEmpty())
        return;
    QDesktopServices::openUrl(QUrl(urlStr));
}

void Backend::startScanForSelected(const QString &source, const QString &colorMode, int dpi, const QString &pageSize,
                                   const QString &format, bool openAfter) {
    if (m_scanRunning || !m_selectedScanner.value(QStringLiteral("available")).toBool())
        return;

    EsclScanRequest req;
    req.primaryUri = m_selectedScanner.value(QStringLiteral("primaryUri")).toString();
    req.fallbackUri = m_selectedScanner.value(QStringLiteral("fallbackUri")).toString();
    req.source = source;
    req.colorMode = colorMode;
    req.dpi = dpi;
    req.pageSize = pageSize;
    req.format = format;
    req.outputDir = EsclScanner::defaultScansDirectory();

    m_scanRunning = true;
    m_scanProgressText = tr("Starting scan…");
    emit scanStateChanged();

    m_service->startScan(
        req,
        [this](int, const QString &stage) {
            m_scanProgressText = stage;
            emit scanStateChanged();
        },
        [this, openAfter](const EsclScanResult &result) {
            m_scanRunning = false;
            m_scanProgressText.clear();
            if (result.cancelled) {
                emit scanStateChanged();
                setStatus(StatusKind::ScanCancelled);
                return;
            }
            if (!result.ok) {
                emit scanStateChanged();
                setStatus(StatusKind::RawError, result.error.isEmpty() ? tr("Scan failed.") : result.error, true);
                return;
            }
            m_lastScanPath = result.filePath;
            m_lastScanFolder = result.folderPath;
            emit scanStateChanged();

            const QString name = QFileInfo(result.filePath).fileName();
            setStatus(StatusKind::DocumentScanned, name);
            m_notifier.notify(tr("Scan finished"), tr("Saved %1.").arg(name), false);
            if (openAfter && !result.filePath.isEmpty())
                openLocalPath(result.filePath);
        });
}

void Backend::cancelActiveScan() {
    if (!m_scanRunning)
        return;
    m_service->cancelScan();
    m_scanRunning = false;
    m_scanProgressText.clear();
    emit scanStateChanged();
    setStatus(StatusKind::ScanCancelled);
}

void Backend::openLocalPath(const QString &path) {
    if (path.isEmpty())
        return;
    QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}
