#include "notifier.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QVariantMap>

Notifier::Notifier(QObject *parent) : QObject(parent) {}

void Notifier::notify(const QString &summary, const QString &body, bool urgent) {
    if (!m_enabled)
        return;

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        return;

    QVariantMap hints;
    hints.insert(QStringLiteral("urgency"), static_cast<uchar>(urgent ? 2 : 1));
    hints.insert(QStringLiteral("desktop-entry"), QStringLiteral("spool"));

    QDBusMessage call = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.Notifications"),
                                                       QStringLiteral("/org/freedesktop/Notifications"),
                                                       QStringLiteral("org.freedesktop.Notifications"),
                                                       QStringLiteral("Notify"));
    call << QStringLiteral("Spool")
         << static_cast<uint>(0)
         << QStringLiteral("spool")
         << summary
         << body
         << QStringList()
         << hints
         << (urgent ? 8000 : 5000);
    bus.asyncCall(call);
}

void Notifier::notifyOnce(const QString &dedupKey, const QString &summary, const QString &body, bool urgent) {
    if (m_sentKeys.contains(dedupKey))
        return;
    m_sentKeys.insert(dedupKey);
    notify(summary, body, urgent);
}

void Notifier::clearDedupKey(const QString &dedupKey) {
    m_sentKeys.remove(dedupKey);
}
