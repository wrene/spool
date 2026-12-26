#include "snmpclient.h"

#include <QHash>
#include <QHostAddress>
#include <QHostInfo>
#include <QRandomGenerator>
#include <QTimer>
#include <QUdpSocket>
#include <memory>

namespace {

constexpr auto kOidDescPrefix = "1.3.6.1.2.1.43.11.1.1.6";
constexpr auto kOidMaxPrefix = "1.3.6.1.2.1.43.11.1.1.8";
constexpr auto kOidLevelPrefix = "1.3.6.1.2.1.43.11.1.1.9";

QByteArray encodeLength(int len) {
    if (len < 0x80)
        return QByteArray(1, static_cast<char>(len));
    if (len < 0x100) {
        QByteArray out;
        out.append(static_cast<char>(0x81));
        out.append(static_cast<char>(len));
        return out;
    }
    QByteArray out;
    out.append(static_cast<char>(0x82));
    out.append(static_cast<char>((len >> 8) & 0xFF));
    out.append(static_cast<char>(len & 0xFF));
    return out;
}

QByteArray encodeTlv(quint8 tag, const QByteArray &payload) {
    QByteArray out;
    out.append(static_cast<char>(tag));
    out.append(encodeLength(payload.size()));
    out.append(payload);
    return out;
}

QByteArray encodeInteger(qint64 value) {
    QByteArray bytes;
    if (value == 0) {
        bytes.append(static_cast<char>(0));
    } else {
        qint64 v = value;
        while (v != 0) {
            bytes.prepend(static_cast<char>(v & 0xFF));
            v >>= 8;
        }
        if (value > 0 && (static_cast<quint8>(bytes.at(0)) & 0x80))
            bytes.prepend(static_cast<char>(0));
    }
    return encodeTlv(0x02, bytes);
}

QByteArray encodeOid(const QString &oid) {
    const QStringList parts = oid.split(QLatin1Char('.'), Qt::SkipEmptyParts);
    if (parts.size() < 2)
        return {};
    QByteArray body;
    const quint32 first = parts[0].toUInt();
    const quint32 second = parts[1].toUInt();
    body.append(static_cast<char>(first * 40 + second));

    for (int i = 2; i < parts.size(); ++i) {
        quint32 arc = parts[i].toUInt();
        QByteArray enc;
        enc.prepend(static_cast<char>(arc & 0x7F));
        arc >>= 7;
        while (arc > 0) {
            enc.prepend(static_cast<char>((arc & 0x7F) | 0x80));
            arc >>= 7;
        }
        body.append(enc);
    }
    return encodeTlv(0x06, body);
}

bool readLength(const QByteArray &buf, int &pos, int &outLen) {
    if (pos >= buf.size())
        return false;
    const quint8 first = static_cast<quint8>(buf.at(pos++));
    if ((first & 0x80) == 0) {
        outLen = first;
        return pos + outLen <= buf.size();
    }
    const int count = first & 0x7F;
    if (count == 0 || count > 3 || pos + count > buf.size())
        return false;
    int len = 0;
    for (int i = 0; i < count; ++i)
        len = (len << 8) | static_cast<quint8>(buf.at(pos++));
    outLen = len;
    return pos + outLen <= buf.size();
}

bool readTlv(const QByteArray &buf, int &pos, quint8 &tag, QByteArray &payload) {
    if (pos >= buf.size())
        return false;
    tag = static_cast<quint8>(buf.at(pos++));
    int len = 0;
    if (!readLength(buf, pos, len))
        return false;
    payload = buf.mid(pos, len);
    pos += len;
    return true;
}

qint64 decodeSignedInt(const QByteArray &bytes) {
    if (bytes.isEmpty())
        return 0;
    qint64 val = (static_cast<quint8>(bytes.at(0)) & 0x80) ? -1 : 0;
    for (int i = 0; i < bytes.size(); ++i)
        val = (val << 8) | static_cast<quint8>(bytes.at(i));
    return val;
}

QString decodeOid(const QByteArray &bytes) {
    if (bytes.isEmpty())
        return {};
    const quint8 first = static_cast<quint8>(bytes.at(0));
    QStringList parts;
    parts << QString::number(first / 40) << QString::number(first % 40);
    int i = 1;
    while (i < bytes.size()) {
        quint32 arc = 0;
        bool more = true;
        int guard = 0;
        while (more && i < bytes.size() && guard++ < 6) {
            const quint8 b = static_cast<quint8>(bytes.at(i++));
            arc = (arc << 7) | (b & 0x7F);
            more = (b & 0x80) != 0;
        }
        parts << QString::number(arc);
    }
    return parts.join(QLatin1Char('.'));
}

QString oidRowKey(const QString &oid, const QString &prefix) {
    if (!oid.startsWith(prefix + QLatin1Char('.')))
        return {};
    return oid.mid(prefix.size() + 1);
}

} // namespace

SnmpClient::SnmpClient(QObject *parent) : QObject(parent) {}

QByteArray SnmpClient::encodeGetNextRequest(quint32 requestId, const QString &oid, const QString &community) {
    const QByteArray varbind = encodeTlv(0x30, encodeOid(oid) + encodeTlv(0x05, {}));
    const QByteArray varbindList = encodeTlv(0x30, varbind);
    const QByteArray pduBody =
        encodeInteger(static_cast<qint64>(requestId & 0x7FFFFFFF)) + encodeInteger(0) + encodeInteger(0) + varbindList;
    const QByteArray pdu = encodeTlv(0xA1, pduBody); // GetNextRequest-PDU
    const QByteArray msgBody = encodeInteger(0) + encodeTlv(0x04, community.toUtf8()) + pdu; // SNMPv1
    return encodeTlv(0x30, msgBody);
}

bool SnmpClient::decodeResponse(const QByteArray &packet, quint32 expectedRequestId, SnmpVarBind *out) {
    int pos = 0;
    quint8 tag = 0;
    QByteArray msg;
    if (!readTlv(packet, pos, tag, msg) || tag != 0x30)
        return false;

    int mpos = 0;
    QByteArray version, community, pdu;
    if (!readTlv(msg, mpos, tag, version) || tag != 0x02)
        return false;
    if (!readTlv(msg, mpos, tag, community) || tag != 0x04)
        return false;
    if (!readTlv(msg, mpos, tag, pdu) || tag != 0xA2) // GetResponse-PDU
        return false;

    int ppos = 0;
    QByteArray reqIdBytes, errStatusBytes, errIndexBytes, vbList;
    if (!readTlv(pdu, ppos, tag, reqIdBytes) || tag != 0x02)
        return false;
    if (static_cast<quint32>(decodeSignedInt(reqIdBytes)) != (expectedRequestId & 0x7FFFFFFF))
        return false;
    if (!readTlv(pdu, ppos, tag, errStatusBytes) || tag != 0x02 || decodeSignedInt(errStatusBytes) != 0)
        return false;
    if (!readTlv(pdu, ppos, tag, errIndexBytes) || tag != 0x02)
        return false;
    if (!readTlv(pdu, ppos, tag, vbList) || tag != 0x30)
        return false;

    int vpos = 0;
    QByteArray vb;
    if (!readTlv(vbList, vpos, tag, vb) || tag != 0x30)
        return false;

    int bpos = 0;
    QByteArray oidBytes, valBytes;
    quint8 valTag = 0;
    if (!readTlv(vb, bpos, tag, oidBytes) || tag != 0x06)
        return false;
    if (!readTlv(vb, bpos, valTag, valBytes))
        return false;

    out->oid = decodeOid(oidBytes);
    if (valTag == 0x02 || valTag == 0x41 || valTag == 0x42) {
        out->isInteger = true;
        out->value = static_cast<int>(decodeSignedInt(valBytes));
    } else if (valTag == 0x04) {
        out->isInteger = false;
        // Strip trailing NUL bytes some printers include in OCTET STRINGs.
        while (valBytes.endsWith('\0'))
            valBytes.chop(1);
        out->value = QString::fromUtf8(valBytes).trimmed();
    } else {
        out->isInteger = false;
        out->value = QString();
    }
    return true;
}

QString SnmpClient::inferColorHexFromName(const QString &name) {
    const QString lower = name.toLower();
    if (lower.contains(QStringLiteral("cyan")))
        return QStringLiteral("#00BCD4");
    if (lower.contains(QStringLiteral("magenta")))
        return QStringLiteral("#E91E63");
    if (lower.contains(QStringLiteral("yellow")))
        return QStringLiteral("#FFD600");
    if (lower.contains(QStringLiteral("black")) || lower.contains(QStringLiteral("schwarz")))
        return QStringLiteral("#D4D4D8");
    return QStringLiteral("#9CA3AF");
}

QString SnmpClient::inferSupplyTypeFromName(const QString &name) {
    const QString lower = name.toLower();
    if (lower.contains(QStringLiteral("drum")) || lower.contains(QStringLiteral("imaging"))
        || lower.contains(QStringLiteral("photoconductor")))
        return QStringLiteral("drum");
    if (lower.contains(QStringLiteral("fuser")) || lower.contains(QStringLiteral("belt"))
        || lower.contains(QStringLiteral("transfer")))
        return QStringLiteral("fuser");
    if (lower.contains(QStringLiteral("waste")) || lower.contains(QStringLiteral("collector")))
        return QStringLiteral("waste");
    if (lower.contains(QStringLiteral("ink")))
        return QStringLiteral("ink");
    return QStringLiteral("toner");
}

void SnmpClient::queryPrinterSupplies(const QString &host, SuppliesCallback callback, int timeoutMs) {
    if (host.trimmed().isEmpty()) {
        callback({});
        return;
    }

    auto startWalk = [this, callback, timeoutMs](const QHostAddress &addr) {
        if (addr.isNull()) {
            callback({});
            return;
        }

        struct WalkState {
            QStringList prefixes{QString::fromLatin1(kOidDescPrefix), QString::fromLatin1(kOidMaxPrefix),
                                 QString::fromLatin1(kOidLevelPrefix)};
            int prefixIndex = 0;
            QString currentOid = QString::fromLatin1(kOidDescPrefix);
            quint32 reqId = QRandomGenerator::global()->generate() & 0x7FFFFFFF;
            int steps = 0;
            bool finished = false;
            QStringList rowOrder;
            QHash<QString, SnmpSupplyReading> rows;
        };

        auto state = std::make_shared<WalkState>();
        auto *socket = new QUdpSocket(this);
        auto *timer = new QTimer(this);
        timer->setSingleShot(true);

        auto finish = [socket, timer, state, callback]() {
            if (state->finished)
                return;
            state->finished = true;
            timer->stop();
            timer->deleteLater();
            socket->close();
            socket->deleteLater();
            QList<SnmpSupplyReading> out;
            for (const QString &key : state->rowOrder) {
                const SnmpSupplyReading &r = state->rows[key];
                if (!r.description.isEmpty() && r.level >= 0)
                    out.append(r);
            }
            callback(out);
        };

        auto sendNext = [socket, timer, state, addr, timeoutMs, finish]() {
            if (state->finished)
                return;
            if (state->steps++ > 48 || state->prefixIndex >= state->prefixes.size()) {
                finish();
                return;
            }
            state->reqId = (state->reqId + 1) & 0x7FFFFFFF;
            const QByteArray pkt = encodeGetNextRequest(state->reqId, state->currentOid);
            socket->writeDatagram(pkt, addr, 161);
            timer->start(timeoutMs);
        };

        connect(timer, &QTimer::timeout, this, finish);
        connect(socket, &QUdpSocket::readyRead, this, [socket, state, sendNext, finish]() {
            while (socket->hasPendingDatagrams()) {
                QByteArray data;
                data.resize(static_cast<int>(socket->pendingDatagramSize()));
                socket->readDatagram(data.data(), data.size());

                SnmpVarBind vb;
                if (!decodeResponse(data, state->reqId, &vb))
                    continue;

                const QString activePrefix = state->prefixes.at(state->prefixIndex);
                const QString key = oidRowKey(vb.oid, activePrefix);
                if (key.isEmpty() || vb.oid == state->currentOid) {
                    state->prefixIndex++;
                    if (state->prefixIndex >= state->prefixes.size()) {
                        finish();
                        return;
                    }
                    state->currentOid = state->prefixes.at(state->prefixIndex);
                    sendNext();
                    return;
                }

                if (!state->rows.contains(key)) {
                    state->rowOrder.append(key);
                    state->rows.insert(key, SnmpSupplyReading{});
                }
                SnmpSupplyReading &row = state->rows[key];
                if (state->prefixIndex == 0 && !vb.isInteger)
                    row.description = vb.value.toString();
                else if (state->prefixIndex == 1 && vb.isInteger)
                    row.maxCapacity = vb.value.toInt();
                else if (state->prefixIndex == 2 && vb.isInteger)
                    row.level = vb.value.toInt();

                state->currentOid = vb.oid;
                sendNext();
                return;
            }
        });

        socket->bind(QHostAddress::AnyIPv4, 0);
        sendNext();
    };

    QHostAddress direct;
    if (direct.setAddress(host)) {
        startWalk(direct);
        return;
    }

    QHostInfo::lookupHost(host, this, [startWalk](const QHostInfo &info) {
        if (info.error() != QHostInfo::NoError || info.addresses().isEmpty()) {
            startWalk(QHostAddress());
            return;
        }
        // Prefer IPv4 for UDP SNMP compatibility with printers.
        for (const QHostAddress &a : info.addresses()) {
            if (a.protocol() == QAbstractSocket::IPv4Protocol) {
                startWalk(a);
                return;
            }
        }
        startWalk(info.addresses().first());
    });
}
