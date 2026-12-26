#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>
#include <QVariant>
#include <functional>

struct SnmpSupplyReading {
    QString description;
    int maxCapacity = 100;
    int level = -1;
};

struct SnmpVarBind {
    QString oid;
    QVariant value; // QString for OCTET STRING, int for INTEGER
    bool isInteger = false;
};

// Lightweight async SNMP v1 client for reading RFC 3805 Printer-MIB supplies
// (1.3.6.1.2.1.43.11.1.1) from network printers such as the Dell C1660w without
// requiring net-snmp / snmpwalk to be installed.
class SnmpClient : public QObject {
    Q_OBJECT

public:
    using SuppliesCallback = std::function<void(const QList<SnmpSupplyReading> &supplies)>;

    explicit SnmpClient(QObject *parent = nullptr);

    void queryPrinterSupplies(const QString &host, SuppliesCallback callback, int timeoutMs = 1800);

    // Pure BER/ASN.1 helpers exposed for deterministic unit tests.
    static QByteArray encodeGetNextRequest(quint32 requestId, const QString &oid,
                                           const QString &community = QStringLiteral("public"));
    static bool decodeResponse(const QByteArray &packet, quint32 expectedRequestId, SnmpVarBind *out);
    static QString inferColorHexFromName(const QString &name);
    static QString inferSupplyTypeFromName(const QString &name);
};
