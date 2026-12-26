// Portal file picker pattern follows Omacut (MIT, David Heinemeier Hansson).
#include "portalfilepicker.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMetaType>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusReply>
#include <QRandomGenerator>
#include <QUrl>
#include <QWindow>

namespace {

constexpr auto kPortalService = "org.freedesktop.portal.Desktop";
constexpr auto kPortalPath = "/org/freedesktop/portal/desktop";
constexpr auto kFileChooserInterface = "org.freedesktop.portal.FileChooser";
constexpr auto kRequestInterface = "org.freedesktop.portal.Request";

struct FilterRule {
    uint type = 0;
    QString pattern;
};

struct PortalFilter {
    QString name;
    QList<FilterRule> rules;
};

QDBusArgument &operator<<(QDBusArgument &arg, const FilterRule &rule) {
    arg.beginStructure();
    arg << rule.type << rule.pattern;
    arg.endStructure();
    return arg;
}

const QDBusArgument &operator>>(const QDBusArgument &arg, FilterRule &rule) {
    arg.beginStructure();
    arg >> rule.type >> rule.pattern;
    arg.endStructure();
    return arg;
}

QDBusArgument &operator<<(QDBusArgument &arg, const PortalFilter &filter) {
    arg.beginStructure();
    arg << filter.name << filter.rules;
    arg.endStructure();
    return arg;
}

const QDBusArgument &operator>>(const QDBusArgument &arg, PortalFilter &filter) {
    arg.beginStructure();
    arg >> filter.name >> filter.rules;
    arg.endStructure();
    return arg;
}

void registerPortalTypes() {
    static bool registered = false;
    if (registered)
        return;
    registered = true;
    qDBusRegisterMetaType<FilterRule>();
    qDBusRegisterMetaType<QList<FilterRule>>();
    qDBusRegisterMetaType<PortalFilter>();
    qDBusRegisterMetaType<QList<PortalFilter>>();
}

} // namespace

Q_DECLARE_METATYPE(FilterRule)
Q_DECLARE_METATYPE(PortalFilter)

PortalFilePicker::PortalFilePicker(QObject *parent)
    : FilePicker(parent),
      m_portalWatcher(kPortalService, QDBusConnection::sessionBus(), QDBusServiceWatcher::WatchForOwnerChange) {
    registerPortalTypes();

    // If the portal disappears or restarts mid-dialog, cancel cleanly so the UI
    // never stays wedged waiting for a response that will never arrive.
    connect(&m_portalWatcher, &QDBusServiceWatcher::serviceOwnerChanged, this,
            [this](const QString &, const QString &, const QString &newOwner) {
                if (!m_requestPath.isEmpty() && newOwner.isEmpty()) {
                    finishRequest();
                    emit failed(tr("The desktop file chooser stopped responding."));
                }
            });

    m_callTimeout.setSingleShot(true);
    m_callTimeout.setInterval(10000);
    connect(&m_callTimeout, &QTimer::timeout, this, [this] {
        if (!m_requestPath.isEmpty()) {
            finishRequest();
            emit failed(tr("The desktop file chooser did not respond."));
        }
    });
}

PortalFilePicker::~PortalFilePicker() {
    finishRequest();
}

void PortalFilePicker::openPpdFile(QWindow *, const QString &title) {
    openWithMode(Mode::Ppd, title);
}

void PortalFilePicker::openPrintFile(QWindow *, const QString &title) {
    openWithMode(Mode::PrintFile, title);
}

void PortalFilePicker::openWithMode(Mode mode, const QString &title) {
    if (!m_requestPath.isEmpty())
        return;
    m_mode = mode;

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        emit failed(tr("Could not connect to the desktop session bus."));
        return;
    }

    const QString token = QStringLiteral("spool_%1").arg(QRandomGenerator::global()->generate());
    QString sender = bus.baseService();
    sender.remove(0, 1);
    sender.replace('.', '_');
    m_requestPath = QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2").arg(sender, token);

    bus.connect(kPortalService, m_requestPath, kRequestInterface, QStringLiteral("Response"), this,
                SLOT(handleResponse(uint, QVariantMap)));

    QVariantMap options;
    options.insert(QStringLiteral("handle_token"), token);
    options.insert(QStringLiteral("multiple"), false);

    QList<PortalFilter> filters;
    if (mode == Mode::Ppd) {
        filters.append({tr("PPD driver files (*.ppd)"), {{0, QStringLiteral("*.ppd")}, {0, QStringLiteral("*.ppd.gz")}}});
    } else {
        filters.append({tr("Printable files"),
                        {{0, QStringLiteral("*.pdf")},
                         {0, QStringLiteral("*.png")},
                         {0, QStringLiteral("*.jpg")},
                         {0, QStringLiteral("*.jpeg")},
                         {0, QStringLiteral("*.txt")},
                         {0, QStringLiteral("*.ps")}}});
    }
    filters.append({tr("All files"), {{0, QStringLiteral("*")}}});
    options.insert(QStringLiteral("filters"), QVariant::fromValue(filters));

    QDBusMessage call = QDBusMessage::createMethodCall(kPortalService, kPortalPath, kFileChooserInterface,
                                                       QStringLiteral("OpenFile"));
    call << QString() << title << options;

    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(call), this);
    m_callTimeout.start();
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher] {
        m_callTimeout.stop();
        QDBusPendingReply<QDBusObjectPath> reply = *watcher;
        watcher->deleteLater();
        if (reply.isError()) {
            finishRequest();
            emit failed(reply.error().message());
            return;
        }
        const QString actualPath = reply.value().path();
        if (!actualPath.isEmpty() && actualPath != m_requestPath) {
            QDBusConnection bus = QDBusConnection::sessionBus();
            bus.disconnect(kPortalService, m_requestPath, kRequestInterface, QStringLiteral("Response"), this,
                           SLOT(handleResponse(uint, QVariantMap)));
            m_requestPath = actualPath;
            bus.connect(kPortalService, m_requestPath, kRequestInterface, QStringLiteral("Response"), this,
                        SLOT(handleResponse(uint, QVariantMap)));
        }
    });
}

void PortalFilePicker::handleResponse(uint response, const QVariantMap &results) {
    finishRequest();
    if (response != 0) {
        emit cancelled();
        return;
    }
    const QStringList uris = results.value(QStringLiteral("uris")).toStringList();
    if (uris.isEmpty()) {
        emit cancelled();
        return;
    }
    const QString localPath = QUrl(uris.first()).toLocalFile();
    if (localPath.isEmpty()) {
        emit failed(tr("The chosen file is not a local path."));
        return;
    }
    if (m_mode == Mode::Ppd)
        emit filePicked(localPath);
    else
        emit printFilePicked(localPath);
}

void PortalFilePicker::finishRequest() {
    m_callTimeout.stop();
    if (m_requestPath.isEmpty())
        return;
    QDBusConnection::sessionBus().disconnect(kPortalService, m_requestPath, kRequestInterface,
                                             QStringLiteral("Response"), this,
                                             SLOT(handleResponse(uint, QVariantMap)));
    m_requestPath.clear();
}
