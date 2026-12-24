#include "backend.h"
#include "portalfilepicker.h"

#include <QFileInfo>
#include <QUrl>
#include <algorithm>

namespace {

bool deviceMatchesPrinter(const DetectedDevice &dev, const PrinterInfo &printer) {
    if (printer.uri.isEmpty())
        return false;
    if (printer.uri.compare(dev.uri, Qt::CaseInsensitive) == 0)
        return true;
    // Match by USB serial number when CUPS appends extra query params like ?interface=0.
    if (!dev.serial.isEmpty()) {
        const QString encoded = QString::fromUtf8(QUrl::toPercentEncoding(dev.serial));
        if (printer.uri.contains(QStringLiteral("serial=") + dev.serial, Qt::CaseInsensitive)
            || printer.uri.contains(QStringLiteral("serial=") + encoded, Qt::CaseInsensitive))
            return true;
    }
    return false;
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
    connect(m_filePicker, &FilePicker::failed, this, [this](const QString &message) {
        setStatus(StatusKind::RawError, message, true);
    });

    refresh();
    loadDrivers();
}

QVariantMap Backend::selectedItem() const {
    if (m_selectedIndex < 0 || m_selectedIndex >= m_items.size())
        return {};
    return m_items.at(m_selectedIndex).toMap();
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
    case StatusKind::CancellingJob:
        return tr("Cancelling job %1…").arg(m_statusArg);
    case StatusKind::JobCancelled:
        return tr("Cancelled job %1.").arg(m_statusArg);
    case StatusKind::ScanDone:
        return tr("Finished scanning for printers.");
    case StatusKind::RawError:
        return m_statusArg;
    }
    return {};
}

void Backend::retranslate() {
    emit statusChanged();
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

void Backend::refresh() {
    const QString keepId = selectedItem().value(QStringLiteral("id")).toString();
    m_service->fetchSnapshot([this, keepId](const Snapshot &snap) {
        m_cupsAvailable = snap.cupsAvailable;
        m_cupsError = snap.cupsError;
        m_printers = snap.printers;
        m_detected = snap.detectedDevices;
        m_jobs = snap.jobs;
        rebuildItems(keepId);
    });
    if (m_driversLoaded)
        loadDrivers(true);
}

void Backend::rebuildItems(const QString &preferId) {
    QVariantList list;

    for (const PrinterInfo &p : m_printers) {
        QVariantMap map;
        map.insert(QStringLiteral("kind"), QStringLiteral("printer"));
        map.insert(QStringLiteral("id"), p.name);
        map.insert(QStringLiteral("title"), p.name);
        map.insert(QStringLiteral("subtitle"), p.model.isEmpty() ? p.uri : p.model);
        map.insert(QStringLiteral("model"), p.model);
        map.insert(QStringLiteral("uri"), p.uri);
        map.insert(QStringLiteral("state"), p.state);
        map.insert(QStringLiteral("stateMessage"), p.stateMessage);
        map.insert(QStringLiteral("isDefault"), p.isDefault);
        map.insert(QStringLiteral("enabled"), p.enabled);
        map.insert(QStringLiteral("transport"), p.uri.startsWith(QStringLiteral("usb://")) ? QStringLiteral("usb")
                                                                                            : QStringLiteral("network"));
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
        map.insert(QStringLiteral("isDefault"), false);
        map.insert(QStringLiteral("enabled"), false);
        map.insert(QStringLiteral("manufacturer"), d.manufacturer);
        map.insert(QStringLiteral("product"), d.product);
        map.insert(QStringLiteral("serial"), d.serial);
        map.insert(QStringLiteral("transport"), d.transport);
        map.insert(QStringLiteral("suggestedName"), d.suggestedName);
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
    rebuildSelectedJobs();
    emit stateChanged();
    emit selectionChanged();
}

void Backend::rebuildSelectedJobs() {
    QVariantList list;
    const QVariantMap sel = selectedItem();
    if (sel.value(QStringLiteral("kind")).toString() == QStringLiteral("printer")) {
        const QString name = sel.value(QStringLiteral("id")).toString();
        for (const PrintJob &j : m_jobs) {
            if (j.printer != name)
                continue;
            QVariantMap map;
            map.insert(QStringLiteral("id"), j.id);
            map.insert(QStringLiteral("printer"), j.printer);
            map.insert(QStringLiteral("owner"), j.owner);
            map.insert(QStringLiteral("sizeBytes"), j.sizeBytes);
            map.insert(QStringLiteral("submitted"), j.submitted);
            list.append(map);
        }
    }
    m_selectedJobs = list;
}

void Backend::selectIndex(int index) {
    if (m_items.isEmpty())
        index = -1;
    else
        index = std::clamp(index, 0, static_cast<int>(m_items.size()) - 1);

    if (index == m_selectedIndex)
        return;
    m_selectedIndex = index;
    rebuildSelectedJobs();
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
    m_service->scanNetworkAndCupsDevices([this, keepId](bool ok, const QList<DetectedDevice> &devices, const QString &error) {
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
                                  setStatus(StatusKind::RawError, error.isEmpty() ? tr("Could not add printer.") : error, true);
                                  return;
                              }
                              clearPickedPpd();
                              setStatus(StatusKind::PrinterAdded, cleanName);
                              emit printerAdded(cleanName);
                              m_service->fetchSnapshot([this, cleanName](const Snapshot &snap) {
                                  m_cupsAvailable = snap.cupsAvailable;
                                  m_cupsError = snap.cupsError;
                                  m_printers = snap.printers;
                                  m_detected = snap.detectedDevices;
                                  m_jobs = snap.jobs;
                                  rebuildItems(cleanName);
                              });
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

void Backend::printTestPageForSelected() {
    const QVariantMap sel = selectedItem();
    if (m_busy || sel.value(QStringLiteral("kind")).toString() != QStringLiteral("printer"))
        return;
    const QString name = sel.value(QStringLiteral("id")).toString();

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
