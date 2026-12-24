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
#include <QtTest>

#include "backend.h"
#include "filepicker.h"
#include "printerservice.h"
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

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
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

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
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
    void openPpdFile(QWindow *, const QString &) override {
        if (!nextPath.isEmpty())
            emit filePicked(nextPath);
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
    QList<DriverInfo> drivers{
        {QStringLiteral("everywhere"), QStringLiteral("IPP Everywhere")},
        {QStringLiteral("drv:///sample.drv/generpcl.ppd"), QStringLiteral("Generic PCL Laser Printer")},
        {QStringLiteral("drv:///sample.drv/generic.ppd"), QStringLiteral("Generic PostScript Printer")},
    };
    QString lastAddedPpd;
    QString lastAddedLocalPpd;
    int testPageCalls = 0;

    void fetchSnapshot(SnapshotCallback callback) override {
        Snapshot snap;
        snap.cupsAvailable = cupsAvailable;
        snap.cupsError = cupsError;
        snap.printers = printers;
        snap.detectedDevices = detected;
        snap.jobs = jobs;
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
        jobs.append({QStringLiteral("%1-%2").arg(name).arg(testPageCalls), name, QStringLiteral("tester"), 12288,
                     QStringLiteral("now")});
        callback(true, {});
    }

    void cancelJob(const QString &jobId, ActionCallback callback) override {
        jobs.removeIf([&](const PrintJob &j) { return j.id == jobId; });
        callback(true, {});
    }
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

        QCOMPARE(printers[1].name, QString("Office_BW"));
        QCOMPARE(printers[1].state, QString("paused"));
        QCOMPARE(printers[1].enabled, false);
        QCOMPARE(printers[1].stateMessage, QString("Paused by user"));
    }

    void parsesLpoptionsModel() {
        const QString quoted = QStringLiteral(
            "copies=1 printer-info='Dell C1660w' "
            "printer-make-and-model='Dell C1660 Foomatic/foo2hbpl1 (recommended)' printer-state=3");
        QCOMPARE(CupsPrinterService::parseLpoptionsModel(quoted),
                 QString("Dell C1660 Foomatic/foo2hbpl1 (recommended)"));

        const QString bare = QStringLiteral("copies=1 printer-make-and-model=GenericPCL printer-state=3");
        QCOMPARE(CupsPrinterService::parseLpoptionsModel(bare), QString("GenericPCL"));
    }

    void parsesLpstatJobsAndDrivers() {
        const QString jobsText = QStringLiteral(
            "Dell_C1660w-14  sunny  24576  Thu 24 Dec 2026 00:45:00 AM CET\n"
            "Office_BW-3     alex   1024   Thu 24 Dec 2026 00:46:00 AM CET\n");
        const QList<PrintJob> jobs = CupsPrinterService::parseLpstatJobs(jobsText);
        QCOMPARE(jobs.size(), 2);
        QCOMPARE(jobs[0].id, QString("Dell_C1660w-14"));
        QCOMPARE(jobs[0].printer, QString("Dell_C1660w"));
        QCOMPARE(jobs[0].sizeBytes, 24576);

        const QString driversText = QStringLiteral(
            "drv:///sample.drv/generpcl.ppd Generic PCL Laser Printer\n"
            "everywhere IPP Everywhere\n");
        const QList<DriverInfo> drivers = CupsPrinterService::parseLpinfoDrivers(driversText);
        QCOMPARE(drivers.size(), 2);
        QCOMPARE(drivers[0].ppd, QString("drv:///sample.drv/generpcl.ppd"));
        QCOMPARE(drivers[0].description, QString("Generic PCL Laser Printer"));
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

        // Non-printer USB device (keyboard, class 03) must be ignored.
        QVERIFY(QDir(sysfs.path()).mkpath("3-5/3-5:1.0"));
        QVERIFY(write(sysfs.filePath("3-5/idVendor"), "1a2c\n"));
        QVERIFY(write(sysfs.filePath("3-5/idProduct"), "4c5e\n"));
        QVERIFY(write(sysfs.filePath("3-5/3-5:1.0/bInterfaceClass"), "03\n"));

        const QList<DetectedDevice> devices = CupsPrinterService::scanUsbPrinters(sysfs.path());
        QCOMPARE(devices.size(), 1);
        QCOMPARE(devices[0].displayName, QString("Dell C1660w Color Printer"));
        QCOMPARE(devices[0].uri, QString("usb://Dell/C1660w%20Color%20Printer?serial=DEMO01234"));
        QCOMPARE(devices[0].suggestedName, QString("Dell_C1660w_Color_Printer"));
    }

    void ranksAndFiltersDrivers() {
        const QList<DriverInfo> drivers{
            {QStringLiteral("raw"), QStringLiteral("Raw Queue")},
            {QStringLiteral("drv:///sample.drv/dymo.ppd"), QStringLiteral("DYMO Label Printer")},
            {QStringLiteral("drv:///sample.drv/generpcl.ppd"), QStringLiteral("Generic PCL Laser Printer")},
            {QStringLiteral("lsb/usr/cupsfilters/Fuji_Xerox-DocuPrint.ppd"), QStringLiteral("Fuji Xerox Laser PDF")},
        };

        const QList<DriverInfo> ranked = CupsPrinterService::rankDrivers(drivers, QStringLiteral("Dell Laser"), {});
        QCOMPARE(ranked.first().ppd, QString("drv:///sample.drv/generpcl.ppd"));
        QCOMPARE(ranked.last().ppd, QString("raw"));

        const QList<DriverInfo> filtered = CupsPrinterService::rankDrivers(drivers, {}, QStringLiteral("xerox"));
        QCOMPARE(filtered.size(), 1);
        QCOMPARE(filtered.first().ppd, QString("lsb/usr/cupsfilters/Fuji_Xerox-DocuPrint.ppd"));
    }

    void backendAddsTestsPausesAndRemovesPrinter() {
        FakePrinterService service;
        FakeFilePicker picker;
        service.detected = {
            {QStringLiteral("usb://Dell/C1660w%20Color%20Printer?serial=ABC123"),
             QStringLiteral("Dell C1660w Color Printer"), QStringLiteral("Dell"), QStringLiteral("C1660w Color Printer"),
             QStringLiteral("ABC123"), QStringLiteral("usb"), QStringLiteral("Dell_C1660w")},
        };

        Backend backend(&service, &picker);
        QCOMPARE(backend.items().size(), 1);
        QCOMPARE(backend.selectedItem().value("kind").toString(), QString("detected"));

        backend.addPrinter(QStringLiteral("Dell_C1660w"),
                           QStringLiteral("usb://Dell/C1660w%20Color%20Printer?serial=ABC123"),
                           QStringLiteral("drv:///sample.drv/generpcl.ppd"), {}, QStringLiteral("Dell C1660w"), true);

        // Once configured, the detected USB device is hidden so it is not shown twice.
        QCOMPARE(backend.items().size(), 1);
        QCOMPARE(backend.selectedItem().value("kind").toString(), QString("printer"));
        QCOMPARE(backend.selectedItem().value("id").toString(), QString("Dell_C1660w"));
        QCOMPARE(backend.selectedItem().value("isDefault").toBool(), true);

        backend.printTestPageForSelected();
        QCOMPARE(service.testPageCalls, 1);
        QCOMPARE(backend.selectedJobCount(), 1);

        const QString jobId = backend.selectedJobs().first().toMap().value("id").toString();
        backend.cancelJob(jobId);
        QCOMPARE(backend.selectedJobCount(), 0);

        backend.toggleSelectedEnabled();
        QCOMPARE(backend.selectedItem().value("enabled").toBool(), false);
        QCOMPARE(backend.selectedItem().value("state").toString(), QString("paused"));

        backend.removeSelectedPrinter();
        // Removing the configured printer surfaces the plugged-in USB device again.
        QCOMPARE(backend.items().size(), 1);
        QCOMPARE(backend.selectedItem().value("kind").toString(), QString("detected"));
    }

    void backendReceivesPickedPpdFromFilePicker() {
        FakePrinterService service;
        FakeFilePicker picker;
        picker.nextPath = QStringLiteral("/tmp/dell-c1660w.ppd");
        Backend backend(&service, &picker);

        backend.choosePpdFile(nullptr);
        QCOMPARE(backend.pickedPpdPath(), QString("/tmp/dell-c1660w.ppd"));
        backend.clearPickedPpd();
        QVERIFY(backend.pickedPpdPath().isEmpty());
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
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
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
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

    void windowDrivesSetupTestPageAndDialogs() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        FakePrinterService service;
        FakeFilePicker picker;
        service.detected = {
            {QStringLiteral("usb://Acme/Laser%201660?serial=DEMO1"), QStringLiteral("Acme Laser 1660"),
             QStringLiteral("Acme"), QStringLiteral("Laser 1660"), QStringLiteral("DEMO1"), QStringLiteral("usb"),
             QStringLiteral("Acme_Laser_1660")},
        };
        Backend backend(&service, &picker);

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

        // The plugged-in USB printer appears and shows its setup card.
        auto *detectedTitle = item(window->contentItem(), "detectedTitle");
        QVERIFY(detectedTitle);
        QCOMPARE(detectedTitle->property("text").toString(), QString("Acme Laser 1660"));

        // Accent button uses theme.accentForeground so it reads on any accent.
        auto *setupBtn = item(window->contentItem(), "setupDetectedButton");
        QVERIFY(setupBtn);
        QCOMPARE(setupBtn->property("contentItem").value<QQuickItem *>()->property("color").value<QColor>(),
                 theme.accentForeground());

        // Space on a detected USB printer opens the pre-filled Add Printer dialog.
        auto *addDialog = window->findChild<QObject *>("addDialog");
        QVERIFY(addDialog);
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_VERIFY(addDialog->property("opened").toBool());

        // Filter drivers to PostScript and verify the matching driver becomes chosen.
        auto *filterField = addDialog->findChild<QQuickItem *>("driverFilterField");
        QVERIFY(filterField);
        filterField->setProperty("text", QString("PostScript"));
        QTRY_COMPARE(addDialog->property("chosenDriverPpd").toString(), QString("drv:///sample.drv/generic.ppd"));

        // Click "Add printer" inside the dialog.
        auto *confirmAdd = addDialog->findChild<QQuickItem *>("confirmAddButton");
        QVERIFY(confirmAdd);
        QMetaObject::invokeMethod(confirmAdd, "clicked");
        QTRY_VERIFY(!addDialog->property("visible").toBool());
        QCOMPARE(service.lastAddedPpd, QString("drv:///sample.drv/generic.ppd"));

        // Now the configured printer detail is shown; pressing Space sends a test page.
        auto *detailTitle = item(window->contentItem(), "detailTitle");
        QVERIFY(detailTitle);
        QCOMPARE(detailTitle->property("text").toString(), QString("Acme_Laser_1660"));

        QTest::keyClick(window, Qt::Key_Space);
        QCOMPARE(service.testPageCalls, 1);
        auto *queueHeader = item(window->contentItem(), "queueHeader");
        QVERIFY(queueHeader);
        QCOMPARE(queueHeader->property("text").toString(), QString("1 print job"));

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
