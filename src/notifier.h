#pragma once

#include <QObject>
#include <QSet>
#include <QString>

// Sends desktop notifications straight over session D-Bus
// (org.freedesktop.Notifications) so dynamic printer/job text never touches a
// shell command line. Respects privacy by omitting document titles unless
// notifyJobNames is enabled, and deduplicates low-toner / offline-job alerts.
class Notifier : public QObject {
    Q_OBJECT

public:
    explicit Notifier(QObject *parent = nullptr);

    void setEnabled(bool enabled) { m_enabled = enabled; }
    bool enabled() const { return m_enabled; }
    void setNotifyJobNames(bool include) { m_notifyJobNames = include; }
    bool notifyJobNames() const { return m_notifyJobNames; }

    void notify(const QString &summary, const QString &body, bool urgent = false);
    void notifyOnce(const QString &dedupKey, const QString &summary, const QString &body, bool urgent = false);
    void clearDedupKey(const QString &dedupKey);

private:
    bool m_enabled = true;
    bool m_notifyJobNames = false;
    QSet<QString> m_sentKeys;
};
