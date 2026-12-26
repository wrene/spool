#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

#include "backend.h"
#include "esclscanner.h"
#include "filepicker.h"
#include "printerservice.h"
#include "snmpclient.h"
#include "theme.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

class FakeFilePicker : public FilePicker {
    Q_OBJECT
public:
    explicit FakeFilePicker(QObject *parent = nullptr) : FilePicker(parent) {}
    QString nextPath;
    QString nextPrintPath;
    void openPpdFile(QWindow *, const QString &) override {
        if (!nextPath.isEmpty())
            emit filePicked(nextPath);
        else
            emit cancelled();
    }
    void openPrintFile(QWindow *, const QString &) override {
        if (!nextPrintPath.isEmpty())
            emit printFilePicked(nextPrintPath);
        else
            emit cancelled();
    }
};

class FakePrinterService : public PrinterService {
    Q_OBJECT
public:
    explicit FakePrinterService(QObject *parent = nullptr) : PrinterService(parent) {}

    bool cupsAvailable = true;
    QString cupsError;
    QList<PrinterInfo> printers;
    QList<DetectedDevice> detected;
    QList<PrintJob> jobs;
    QList<PrintJob> completedJobs;
    QList<DriverInfo> drivers{
        {QStringLiteral("everywhere"), QStringLiteral("IPP Everywhere")},
        {QStringLiteral("drv:///sample.drv/generpcl.ppd"), QStringLiteral("Generic PCL Laser Printer")},
        {QStringLiteral("drv:///sample.drv/generic.ppd"), QStringLiteral("Generic PostScript Printer")},
    };
    QString lastAddedPpd;
    QString lastAddedLocalPpd;
    int testPageCalls = 0;
    int colorTestPageCalls = 0;
    PrintFileRequest lastPrintRequest;
    PrinterOptions lastSavedOptions;
    EsclScanRequest lastScanRequest;
    int scanCalls = 0;

    void fetchSnapshot(SnapshotCallback callback) override {
        Snapshot snap;
        snap.cupsAvailable = cupsAvailable;
        snap.cupsError = cupsError;
        snap.printers = printers;
        snap.detectedDevices = detected;
        snap.jobs = jobs;
        snap.completedJobs = completedJobs;
        callback(snap);
    }

    void fetchDrivers(DriversCallback callback) override { callback(true, drivers, {}); }
    void scanNetworkAndCupsDevices(DevicesCallback callback) override { callback(true, detected, {}); }

    void addPrinter(const QString &name, const QString &uri, const QString &driverPpd, const QString &localPpdPath,
                    const QString &, bool makeDefault, ActionCallback callback) override {
        lastAddedPpd = driverPpd;
        lastAddedLocalPpd = localPpdPath;
        if (makeDefault) {
            for (auto &p : printers)
                p.isDefault = false;
        }
        PrinterInfo info;
        info.name = name;
        info.uri = uri;
        info.model = localPpdPath.isEmpty() ? driverPpd : QFileInfo(localPpdPath).fileName();
        info.state = QStringLiteral("idle");
        info.isDefault = makeDefault || printers.isEmpty();
        info.enabled = true;
        info.loadedPaper = QStringLiteral("A4");
        info.webUrl = CupsPrinterService::deriveWebUrl(info);
        printers.append(info);
        callback(true, {});
    }

    void removePrinter(const QString &name, ActionCallback callback) override {
        printers.removeIf([&](const PrinterInfo &p) { return p.name == name; });
        jobs.removeIf([&](const PrintJob &j) { return j.printer == name; });
        callback(true, {});
    }

    void setDefaultPrinter(const QString &name, ActionCallback callback) override {
        for (auto &p : printers)
            p.isDefault = (p.name == name);
        callback(true, {});
    }

    void setPrinterEnabled(const QString &name, bool enabled, ActionCallback callback) override {
        for (auto &p : printers) {
            if (p.name == name) {
                p.enabled = enabled;
                p.state = enabled ? QStringLiteral("idle") : QStringLiteral("paused");
            }
        }
        callback(true, {});
    }

    void printTestPage(const QString &name, ActionCallback callback) override {
        ++testPageCalls;
        jobs.append({QStringLiteral("%1-%2").arg(name).arg(testPageCalls), name, QStringLiteral("Spool Test Page"),
                     QStringLiteral("tester"), 12288, QStringLiteral("now"), QStringLiteral("waiting"), 0, 1, false,
                     QStringLiteral("pdf")});
        callback(true, {});
    }

    void printColorTestPage(const QString &name, ActionCallback callback) override {
        ++colorTestPageCalls;
        jobs.append({QStringLiteral("%1-c%2").arg(name).arg(colorTestPageCalls), name,
                     QStringLiteral("Spool CMYK Color Test"), QStringLiteral("tester"), 24576, QStringLiteral("now"),
                     QStringLiteral("waiting"), 0, 1, false, QStringLiteral("pdf")});
        callback(true, {});
    }

    void printFile(const PrintFileRequest &request, ActionCallback callback) override {
        lastPrintRequest = request;
        jobs.append({QStringLiteral("%1-f1").arg(request.printerName), request.printerName,
                     QFileInfo(request.filePath).fileName(), QStringLiteral("tester"), 4096, QStringLiteral("now"),
                     QStringLiteral("waiting"), 0, 1, false, CupsPrinterService::inferFileType(request.filePath)});
        callback(true, {});
    }

    void cancelJob(const QString &jobId, ActionCallback callback) override {
        jobs.removeIf([&](const PrintJob &j) { return j.id == jobId; });
        callback(true, {});
    }

    void cancelAllJobs(const QString &printerName, ActionCallback callback) override {
        jobs.removeIf([&](const PrintJob &j) { return j.printer == printerName; });
        callback(true, {});
    }

    void holdJob(const QString &jobId, ActionCallback callback) override {
        for (auto &j : jobs) {
            if (j.id == jobId)
                j.state = QStringLiteral("held");
        }
        callback(true, {});
    }

    void releaseJob(const QString &jobId, ActionCallback callback) override {
        for (auto &j : jobs) {
            if (j.id == jobId)
                j.state = QStringLiteral("waiting");
        }
        callback(true, {});
    }

    void reprintJob(const QString &jobId, ActionCallback callback) override {
        for (const auto &j : completedJobs) {
            if (j.id == jobId) {
                PrintJob copy = j;
                copy.id = j.id + QStringLiteral("-reprint");
                copy.completed = false;
                copy.state = QStringLiteral("waiting");
                jobs.append(copy);
            }
        }
        callback(true, {});
    }

    void savePrinterOptions(const QString &printerName, const PrinterOptions &options, ActionCallback callback) override {
        lastSavedOptions = options;
        for (auto &p : printers) {
            if (p.name == printerName) {
                p.options = options;
                p.loadedPaper = options.paperSize;
            }
        }
        callback(true, {});
    }

    void setPrinterSnmpHost(const QString &printerName, const QString &host) override {
        for (auto &p : printers) {
            if (p.name == printerName)
                p.snmpHost = host.trimmed();
        }
    }

    void startScan(const EsclScanRequest &request, ScanProgressCallback onProgress,
                   ScanFinishedCallback onFinished) override {
        ++scanCalls;
        lastScanRequest = request;
        onProgress(1, QStringLiteral("Scanning page 1…"));
        onFinished({true, false, QStringLiteral("/tmp/Scan 2026-12-26.pdf"), QStringLiteral("/tmp"), 1, {}});
    }

    void cancelScan() override {}
};

} // namespace

class SpoolTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void parsesLpstatStatusAndPpdNickName() {
        QTemporaryDir ppdDir;
        QVERIFY(write(ppdDir.filePath("Dell_C1660w.ppd"), "*PPD-Adobe: \"4.3\"\n*NickName: \"Dell C1660w Color Laser\"\n"));

        const QString sample = QStringLiteral(
            "printer Dell_C1660w is idle.  enabled since Thu Dec 24 00:40:00 2026\n"
            "printer Office_BW disabled since Thu Dec 24 00:41:00 2026 -\n"
            "\tPaused by user\n"
            "system default destination: Dell_C1660w\n"
            "device for Dell_C1660w: usb://Dell/C1660w%20Color%20Printer?serial=DEMO01234\n"
            "device for Office_BW: ipp://office.local:631/ipp/print\n");

        const QList<PrinterInfo> printers = CupsPrinterService::parseLpstatStatus(sample, ppdDir.path());
        QCOMPARE(printers.size(), 2);
        QCOMPARE(printers[0].name, QString("Dell_C1660w"));
        QCOMPARE(printers[0].state, QString("idle"));
        QCOMPARE(printers[0].isDefault, true);
        QCOMPARE(printers[0].enabled, true);
        QCOMPARE(printers[0].model, QString("Dell C1660w Color Laser"));
        QCOMPARE(printers[0].uri, QString("usb://Dell/C1660w%20Color%20Printer?serial=DEMO01234"));
        QCOMPARE(printers[1].webUrl, QString("http://office.local/"));
    }

    void parsesIppPrinterAttributesAndJobs() {
        const QString ippAttr = QStringLiteral(
            "        marker-names (1setOf nameWithoutLanguage) = Black,Cyan,Magenta,Yellow,Imaging Drum\n"
            "        marker-levels (1setOf integer) = 85,40,12,70,65\n"
            "        marker-colors (1setOf nameWithoutLanguage) = #000000,#00FFFF,#FF00FF,#FFFF00,#888888\n"
            "        marker-types (1setOf keyword) = toner,toner,toner,toner,opc\n"
            "        media-default (keyword) = iso_a4_210x297mm\n"
            "        media-supported (1setOf keyword) = iso_a4_210x297mm,na_letter_8.5x11in,na_legal_8.5x14in\n"
            "        color-supported (boolean) = true\n"
            "        print-color-mode-default (keyword) = color\n"
            "        sides-supported (1setOf keyword) = one-sided,two-sided-long-edge\n"
            "        sides-default (keyword) = two-sided-long-edge\n"
            "        printer-state-reasons (keyword) = media-empty-error\n"
            "        printer-more-info (uri) = http://dell.local/status\n");

        PrinterInfo info;
        info.name = QStringLiteral("Dell_C1660w");
        info.state = QStringLiteral("idle");
        CupsPrinterService::applyIppPrinterAttributes(ippAttr, &info);

        QCOMPARE(info.loadedPaper, QString("A4"));
        QCOMPARE(info.options.duplex, QString("long-edge"));
        QCOMPARE(info.options.supportsDuplex, true);
        QCOMPARE(info.webUrl, QString("http://dell.local/status"));
        QCOMPARE(info.hasAlert, true);
        QCOMPARE(info.state, QString("error"));
        QCOMPARE(info.stateReason, QString("Out of paper"));
        QCOMPARE(info.supplies.size(), 5);
        QCOMPARE(info.supplies[0].colorHex, QString("#D4D4D8")); // Black lifted for dark track legibility
        QCOMPARE(info.supplies[2].isLow, true);                  // Magenta at 12%
        QCOMPARE(info.supplies[4].type, QString("drum"));

        const QString ippJobs = QStringLiteral(
            "        job-id (integer) = 41\n"
            "        job-name (nameWithoutLanguage) = Quarterly report.pdf\n"
            "        job-originating-user-name (nameWithoutLanguage) = alex\n"
            "        job-k-octets (integer) = 512\n"
            "        job-state (enum) = processing\n"
            "        job-impressions-completed (integer) = 3\n"
            "        job-impressions (integer) = 10\n");

        const QList<PrintJob> jobs = CupsPrinterService::parseIppJobs(ippJobs, QStringLiteral("Dell_C1660w"), false);
        QCOMPARE(jobs.size(), 1);
        QCOMPARE(jobs[0].id, QString("Dell_C1660w-41"));
        QCOMPARE(jobs[0].title, QString("Quarterly report.pdf"));
        QCOMPARE(jobs[0].state, QString("printing"));
        QCOMPARE(jobs[0].pagesCompleted, 3);
        QCOMPARE(jobs[0].totalPages, 10);
        QCOMPARE(jobs[0].fileType, QString("pdf"));
    }

    void encodesAndDecodesSnmpPackets() {
        const QByteArray req = SnmpClient::encodeGetNextRequest(42, QStringLiteral("1.3.6.1.2.1.43.11.1.1.6"));
        QVERIFY(!req.isEmpty());
        QCOMPARE(static_cast<quint8>(req.at(0)), quint8(0x30));

        // Craft a minimal SNMPv1 GetResponse packet returning INTEGER 75 for OID 1.3.6.1.2.1.43.11.1.1.9.1.1
        const QByteArray resp = QByteArray::fromHex(
            "302b"
            "020100"
            "04067075626c6963"
            "a21e"
            "02012a"
            "020100"
            "020100"
            "3013"
            "3011"
            "060c2b060102012b0b0101090101"
            "02014b");
        SnmpVarBind vb;
        QVERIFY(SnmpClient::decodeResponse(resp, 42, &vb));
        QCOMPARE(vb.oid, QString("1.3.6.1.2.1.43.11.1.1.9.1.1"));
        QVERIFY(vb.isInteger);
        QCOMPARE(vb.value.toInt(), 75);
        QCOMPARE(SnmpClient::inferColorHexFromName(QStringLiteral("Cyan Toner Cartridge")), QString("#00BCD4"));
    }

    void parsesEsclScannerRecordsAndBuildsXml() {
        const QString avahi = QStringLiteral(
            "=;wlan0;IPv4;Brother\\032MFP;_uscans._tcp;local;brother.local;192.168.1.40;443;\"rs=eSCL\"\n"
            "=;wlan0;IPv4;Brother\\032MFP;_uscan._tcp;local;brother.local;192.168.1.40;80;\"rs=eSCL\"\n");
        const auto scanners = EsclScanner::parseAvahiScanRecords(avahi);
        QCOMPARE(scanners.size(), 1);
        QCOMPARE(scanners[0].primaryUri, QString("https://192.168.1.40:443/eSCL"));
        QCOMPARE(scanners[0].fallbackUri, QString("http://192.168.1.40:80/eSCL"));

        EsclScannerEndpoint ep = scanners[0];
        const QByteArray caps =
            "<scan:ScannerCapabilities xmlns:scan=\"http://schemas.hp.com/imaging/escl/2011/05/03\">"
            "<scan:Platen><scan:PlatenInputCaps><scan:SettingProfiles><scan:SettingProfile>"
            "<scan:ColorModes><scan:ColorMode>RGB24</scan:ColorMode><scan:ColorMode>Grayscale8</scan:ColorMode></scan:ColorModes>"
            "<scan:DocumentFormats><pwg:DocumentFormat>application/pdf</pwg:DocumentFormat></scan:DocumentFormats>"
            "<scan:SupportedResolutions><scan:DiscreteResolutions><scan:DiscreteResolution>"
            "<scan:XResolution>300</scan:XResolution></scan:DiscreteResolution></scan:DiscreteResolutions></scan:SupportedResolutions>"
            "</scan:SettingProfile></scan:SettingProfiles></scan:PlatenInputCaps></scan:Platen>"
            "<scan:Adf/></scan:ScannerCapabilities>";
        EsclScanner::parseCapabilitiesXml(caps, &ep);
        QVERIFY(ep.sources.contains(QStringLiteral("Auto")));
        QVERIFY(ep.sources.contains(QStringLiteral("Feeder")));
        QCOMPARE(ep.resolutions, QList<int>({300}));

        QVERIFY(EsclScanner::parseFeederLoadedFromStatusXml("<scan:ScannerStatus><scan:AdfState>ScannerAdfLoaded</scan:AdfState></scan:ScannerStatus>"));
        const QByteArray xml = EsclScanner::buildScanSettingsXml(QStringLiteral("Feeder"), QStringLiteral("Grey"), 300,
                                                                 QStringLiteral("A4"), QStringLiteral("PDF"));
        QVERIFY(xml.contains("Grayscale8"));
        QVERIFY(xml.contains("application/pdf"));
        QVERIFY(xml.contains("Feeder"));
    }

    void generatesColorCalibrationPostScript() {
        const QByteArray ps = CupsPrinterService::buildColorTestPostScript(QStringLiteral("Dell_C1660w"));
        QVERIFY(ps.startsWith("%!PS-Adobe-3.0"));
        QVERIFY(ps.contains("setcmykcolor"));
        QVERIFY(ps.contains("Dell_C1660w"));
    }

    void parsesDellUsbStatusBlock() {
        const QString devId = QStringLiteral(
            "MFG:Dell;CMD:PJL,RASTER,DOWNLOAD,HBPL;MDL:C1660w Color Printer;CID:DellPtrV010C02R0;"
            "DES:Dell C1660w Color Printer;CLS:PRINTER;"
            "STS:AAARBQD/AP8AAAAAAAQAARQmKCNQI1AjAAAAAAADUAAAAAAAAAAAAAAAAAAAAAAA4AAAAAAAAAAQDA==;");
        const QList<TonerSupply> supplies = CupsPrinterService::parseDellUsbStatusDeviceId(devId);
        QCOMPARE(supplies.size(), 4);
        QCOMPARE(supplies[0].name, QString("Black"));
        QCOMPARE(supplies[0].level, 80);
        QCOMPARE(supplies[0].isLow, false);
        QCOMPARE(supplies[1].name, QString("Cyan"));
        QCOMPARE(supplies[1].level, 80);
        QCOMPARE(supplies[2].name, QString("Magenta"));
        QCOMPARE(supplies[2].level, 40);
        QCOMPARE(supplies[2].isLow, false);
        QCOMPARE(supplies[3].name, QString("Yellow"));
        QCOMPARE(supplies[3].level, 20);
        QCOMPARE(supplies[3].isLow, true);
    }

    void parsesLpoptionsModel() {
        const QString quoted = QStringLiteral(
            "copies=1 printer-info='Dell C1660w' "
            "printer-make-and-model='Dell C1660 Foomatic/foo2hbpl1 (recommended)' printer-state=3");
        QCOMPARE(CupsPrinterService::parseLpoptionsModel(quoted),
                 QString("Dell C1660 Foomatic/foo2hbpl1 (recommended)"));
    }

    void scansUsbPrintersFromSysfs() {
        QTemporaryDir sysfs;
        QVERIFY(QDir(sysfs.path()).mkpath("3-8/3-8:1.0"));
        QVERIFY(write(sysfs.filePath("3-8/idVendor"), "413c\n"));
        QVERIFY(write(sysfs.filePath("3-8/idProduct"), "5648\n"));
        QVERIFY(write(sysfs.filePath("3-8/manufacturer"), "Dell\n"));
        QVERIFY(write(sysfs.filePath("3-8/product"), "C1660w Color Printer\n"));
        QVERIFY(write(sysfs.filePath("3-8/serial"), "DEMO01234\n"));
        QVERIFY(write(sysfs.filePath("3-8/3-8:1.0/bInterfaceClass"), "07\n"));

        const QList<DetectedDevice> devices = CupsPrinterService::scanUsbPrinters(sysfs.path());
        QCOMPARE(devices.size(), 1);
        PrinterInfo usbPrinter;
        usbPrinter.uri = QStringLiteral("usb://Dell/C1660w%20Color%20Printer?serial=DEMO01234");
        QVERIFY(CupsPrinterService::isUsbPrinterConnected(usbPrinter, devices));
        QVERIFY(!CupsPrinterService::isUsbPrinterConnected(usbPrinter, {}));
    }

    void backendDrivesQueuePrintScanAndOptions() {
        FakePrinterService service;
        FakeFilePicker picker;
        PrinterInfo p;
        p.name = QStringLiteral("Dell_C1660w");
        p.uri = QStringLiteral("ipps://dell.local:631/ipp/print");
        p.state = QStringLiteral("idle");
        p.enabled = true;
        p.isDefault = true;
        p.supplies = {{QStringLiteral("Cyan"), QStringLiteral("#00BCD4"), 10, QStringLiteral("toner"), true}};
        p.scanner.available = true;
        p.scanner.primaryUri = QStringLiteral("https://dell.local:443/eSCL");
        service.printers = {p};
        service.completedJobs = {{QStringLiteral("Dell_C1660w-1"), QStringLiteral("Dell_C1660w"),
                                  QStringLiteral("Invoice.pdf"), QStringLiteral("alex"), 8192, QStringLiteral("09:00"),
                                  QStringLiteral("completed"), 1, 1, true, QStringLiteral("pdf")}};

        Backend backend(&service, &picker);
        backend.setNotificationsEnabled(false);

        // Two-click test page confirmation: first call arms, second call sends.
        backend.requestTestPageForSelected();
        QCOMPARE(backend.confirmingTestPage(), true);
        QCOMPARE(service.testPageCalls, 0);
        backend.requestTestPageForSelected();
        QCOMPARE(backend.confirmingTestPage(), false);
        QCOMPARE(service.testPageCalls, 1);

        // CMYK color test page + hold/resume + cancel all jobs.
        backend.printColorTestPageForSelected();
        QCOMPARE(service.colorTestPageCalls, 1);
        QCOMPARE(backend.selectedJobCount(), 2);

        const QString firstJobId = backend.selectedJobs().first().toMap().value("id").toString();
        backend.holdJob(firstJobId);
        QCOMPARE(backend.selectedJobs().first().toMap().value("state").toString(), QString("held"));
        backend.releaseJob(firstJobId);
        QCOMPARE(backend.selectedJobs().first().toMap().value("state").toString(), QString("waiting"));

        backend.cancelAllJobsForSelected();
        QCOMPARE(backend.selectedJobCount(), 0);

        // Reprint completed job.
        backend.reprintJob(QStringLiteral("Dell_C1660w-1"));
        QCOMPARE(backend.selectedJobCount(), 1);

        // Save defaults.
        backend.saveSelectedOptions(QStringLiteral("mono"), QStringLiteral("long-edge"), QStringLiteral("Letter"),
                                    QStringLiteral("high"));
        QCOMPARE(service.lastSavedOptions.colorMode, QString("mono"));
        QCOMPARE(backend.selectedItem().value("loadedPaper").toString(), QString("Letter"));

        // Drag-and-drop / quick print.
        QTemporaryDir tmp;
        const QString pdfPath = tmp.filePath(QStringLiteral("sample.pdf"));
        QVERIFY(write(pdfPath, "%PDF-1.4\n"));
        backend.acceptDroppedUrls({QUrl::fromLocalFile(pdfPath)});
        QCOMPARE(backend.pendingPrintFile(), pdfPath);
        backend.printPendingFile(2, QStringLiteral("mono"), QStringLiteral("none"), QStringLiteral("A4"),
                                 QStringLiteral("1-2"));
        QCOMPARE(service.lastPrintRequest.copies, 2);
        QCOMPARE(service.lastPrintRequest.colorMode, QString("mono"));
        QCOMPARE(service.lastPrintRequest.pageRange, QString("1-2"));

        // AirScan eSCL scan.
        backend.startScanForSelected(QStringLiteral("Auto"), QStringLiteral("Colour"), 300, QStringLiteral("A4"),
                                     QStringLiteral("PDF"), false);
        QCOMPARE(service.scanCalls, 1);
        QCOMPARE(backend.lastScanPath(), QString("/tmp/Scan 2026-12-26.pdf"));
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        hyprland->write("configreloaded>>\n");
        hyprland->flush();
        QTRY_COMPARE(theme.radius(), 10);
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
    }

    void englishCatalogListsEveryString() {
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowDrivesEnhancedUiWithoutWarnings() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        DemoPrinterService service;
        FakeFilePicker picker;
        Backend backend(&service, &picker);
        backend.setNotificationsEnabled(false);

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
        connect(&translator, &Translator::changed, &backend, &Backend::retranslate);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        // Configured printer with clean friendly name (no underscores), toner bars, and scanner tabs is shown.
        auto *detailTitle = item(window->contentItem(), "detailTitle");
        QVERIFY(detailTitle);
        QCOMPARE(detailTitle->property("text").toString(), QString("Desk Color Laser"));
        QCOMPARE(CupsPrinterService::friendlyPrinterName(QStringLiteral("Dell_C1660w_Color_Printer")),
                 QString("Dell C1660w Color Printer"));
        auto *tonerCard = item(window->contentItem(), "tonerCard");
        QVERIFY(tonerCard && tonerCard->property("visible").toBool());

        // Toggle settings drawer with E.
        auto *settingsDrawer = item(window->contentItem(), "settingsDrawer");
        QVERIFY(settingsDrawer);
        QVERIFY(!settingsDrawer->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_E);
        QTRY_VERIFY(settingsDrawer->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_E);
        QTRY_VERIFY(!settingsDrawer->property("visible").toBool());

        // Switch to Scan tab with S.
        auto *scanContent = item(window->contentItem(), "scanTabContent");
        QVERIFY(scanContent);
        QVERIFY(!scanContent->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_S);
        QTRY_VERIFY(scanContent->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_S);
        QTRY_VERIFY(!scanContent->property("visible").toBool());

        // T arms two-click test page confirmation; second T queues test page.
        QCOMPARE(backend.confirmingTestPage(), false);
        QTest::keyClick(window, Qt::Key_T);
        QTRY_COMPARE(backend.confirmingTestPage(), true);
        QTest::keyClick(window, Qt::Key_T);
        QTRY_COMPARE(backend.confirmingTestPage(), false);
        QCOMPARE(backend.selectedJobCount(), 3);

        // X cancels selected job.
        QTest::keyClick(window, Qt::Key_X);
        QTRY_COMPARE(backend.selectedJobCount(), 2);

        // Quick Print dialog opens when a file is dropped.
        const QString samplePdf = dir.filePath(QStringLiteral("report.pdf"));
        QVERIFY(write(samplePdf, "%PDF-1.4\n"));
        backend.acceptDroppedUrls({QUrl::fromLocalFile(samplePdf)});
        auto *quickPrint = window->findChild<QObject *>("quickPrintDialog");
        QVERIFY(quickPrint);
        QTRY_VERIFY(quickPrint->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!quickPrint->property("visible").toBool());

        // Shortcuts overlay opens with ? and closes with Escape.
        auto *help = window->findChild<QObject *>("help");
        QVERIFY(help);
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(SpoolTests)
#include "spool_tests.moc"
