#include "feed.h"

#include <QCryptographicHash>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>
#include <QtGlobal>

QByteArray cramResponse(const QByteArray &cram, const QByteArray &key) {
    // SHA-256 of "cram|key", hex, then a dash and the last five key characters.
    // The key itself never goes on the wire.
    const QByteArray hash = QCryptographicHash::hash(cram + "|" + key, QCryptographicHash::Sha256).toHex();
    return hash + "-" + key.right(5);
}

QString gatewayHost(const QString &dataset) {
    return dataset.toLower().replace('.', '-') + ".lsg.databento.com";
}

QHash<QString, QString> parseControl(const QString &line) {
    QHash<QString, QString> fields;
    for (const QString &part : line.split('|')) {
        const int eq = part.indexOf('=');
        if (eq <= 0)
            continue;
        fields.insert(part.left(eq).trimmed(), part.mid(eq + 1).trimmed());
    }
    return fields;
}

QStringList subscribeLines(const QString &schema, const QString &stype, const QStringList &symbols, qint64 startNs, int chunk) {
    QStringList names = symbols;
    if (names.isEmpty())
        names = QStringList{"ALL_SYMBOLS"};
    const int size = qMax(1, chunk);
    QStringList lines;
    const int width = (names.size() == 1 && names.first() == "ALL_SYMBOLS") ? names.size() : size;
    for (int offset = 0; offset < names.size(); offset += width) {
        const QStringList group = names.mid(offset, width);
        const bool last = offset + width >= names.size();
        QString line = QString("schema=%1|stype_in=%2|symbols=%3").arg(schema, stype, group.join(','));
        if (startNs > 0)
            line += "|start=" + QString::number(startNs);
        line += last ? "|is_last=1" : "|is_last=0";
        lines.append(line);
    }
    return lines;
}

double scalePrice(double raw) {
    if (!qIsFinite(raw))
        return 0;
    // Databento prices are fixed-point with a 1e-9 scale. A value that is
    // already a decimal (pretty JSON, or a fixture) stays as it is.
    if (qAbs(raw) >= 1000000.0)
        return raw / 1e9;
    return raw;
}

qint64 parseTimestamp(const QString &text) {
    bool ok = false;
    const qint64 digits = text.toLongLong(&ok);
    if (ok)
        return digits;
    QString trimmed = text.trimmed();
    const int dot = trimmed.indexOf('.');
    if (dot >= 0) {
        const int zone = trimmed.indexOf('Z', dot);
        const int end = zone >= 0 ? zone : trimmed.size();
        const QString fraction = trimmed.mid(dot + 1, end - dot - 1).left(3).leftJustified(3, '0');
        trimmed = trimmed.left(dot + 1) + fraction + (zone >= 0 ? "Z" : QString());
    }
    QDateTime date = QDateTime::fromString(trimmed, Qt::ISODateWithMs);
    if (!date.isValid())
        date = QDateTime::fromString(trimmed, Qt::ISODate);
    if (!date.isValid())
        return 0;
    return date.toMSecsSinceEpoch() * 1000000LL;
}

static QString firstText(const QJsonObject &object, std::initializer_list<const char *> keys) {
    for (const char *key : keys) {
        const QString value = object.value(QLatin1String(key)).toString();
        if (!value.isEmpty())
            return value;
    }
    return {};
}

LiveEvent parseLiveLine(const QByteArray &line) {
    LiveEvent event;
    const QByteArray trimmed = line.trimmed();
    if (trimmed.isEmpty())
        return event;
    if (trimmed.at(0) != '{') {
        if (trimmed.contains('=')) {
            event.kind = LiveEvent::Control;
            event.fields = parseControl(QString::fromUtf8(trimmed));
        }
        return event;
    }
    QJsonParseError parse;
    const QJsonDocument document = QJsonDocument::fromJson(trimmed, &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject())
        return event;
    const QJsonObject object = document.object();
    const QString err = firstText(object, {"err", "error", "detail"});
    if (!err.isEmpty()) {
        event.kind = LiveEvent::Error;
        event.error = err;
        return event;
    }
    const QJsonObject header = object.value("hd").toObject();
    const QJsonValue idValue = object.contains("instrument_id") ? object.value("instrument_id") : header.value("instrument_id");
    event.instrumentId = idValue.toVariant().toUInt();
    const QJsonValue tsValue = object.contains("ts_event") ? object.value("ts_event") : header.value("ts_event");
    event.tsNs = tsValue.isDouble() ? qint64(tsValue.toDouble()) : parseTimestamp(tsValue.toString());
    event.symbol = firstText(object, {"stype_out_symbol", "raw_symbol", "symbol"});
    event.pair = firstText(object, {"group", "asset", "stype_in_symbol"});
    if (object.contains("close")) {
        const QJsonValue close = object.value("close");
        event.close = scalePrice(close.isString() ? close.toString().toDouble() : close.toDouble());
        event.kind = event.close > 0 ? LiveEvent::Bar : LiveEvent::Ignore;
        return event;
    }
    if (!event.symbol.isEmpty())
        event.kind = LiveEvent::Mapping;
    return event;
}

QStringList fallbackMarkets() {
    return {"GLBX.MDP3", "XNAS.ITCH", "XBOS.ITCH", "EQUS.MINI", "DBEQ.BASIC", "OPRA.PILLAR"};
}

void LiveWorker::post(const Job &job) {
    {
        QMutexLocker lock(&m_mutex);
        if (m_busy)
            return;
        m_job = job;
        m_busy = true;
        m_abort = false;
    }
    QMetaObject::invokeMethod(this, "run", Qt::QueuedConnection);
}

QVector<Tick> LiveWorker::takeTicks() {
    return m_mailbox.take();
}

QStringList LiveWorker::heard() const {
    QMutexLocker lock(&m_mutex);
    return m_heard;
}

int LiveWorker::dropped() const {
    return m_mailbox.dropped();
}

QString LiveWorker::errorCode() const {
    QMutexLocker lock(&m_mutex);
    return m_errorCode;
}

QString LiveWorker::errorArg() const {
    QMutexLocker lock(&m_mutex);
    return m_errorArg;
}

void LiveWorker::scheduleFlush() {
    bool queued = false;
    {
        QMutexLocker lock(&m_mutex);
        queued = m_flushQueued;
        m_flushQueued = true;
    }
    if (!queued)
        QMetaObject::invokeMethod(this, "flush", Qt::QueuedConnection);
}

void LiveWorker::flush() {
    {
        QMutexLocker lock(&m_mutex);
        m_flushQueued = false;
    }
    emit batchReady();
}

void LiveWorker::fail(const QString &code, const QString &arg) {
    {
        QMutexLocker lock(&m_mutex);
        if (m_errorCode.isEmpty()) {
            m_errorCode = code;
            m_errorArg = arg;
        }
    }
    // Queued so a socket error inside readyRead does not destroy the socket
    // while its signal is still running.
    QMetaObject::invokeMethod(this, "finish", Qt::QueuedConnection);
}

void LiveWorker::finish() {
    if (m_done)
        return;
    m_done = true;
    if (m_budget) {
        m_budget->stop();
        m_budget->deleteLater();
        m_budget = nullptr;
    }
    if (m_socket) {
        m_socket->disconnect(this);
        m_socket->abort();
        m_socket->deleteLater();
        m_socket = nullptr;
    }
    if (m_loop)
        m_loop->quit();
    {
        QMutexLocker lock(&m_mutex);
        m_busy = false;
        m_phase = Idle;
    }
    emit batchReady();
    emit stepFinished();
}

void LiveWorker::abort() {
    m_abort = true;
    if (m_loop)
        m_loop->quit();
    fail("aborted");
}

QStringList LiveWorker::fetchDatasets(const QByteArray &key, QString *code, QString *arg) {
    QNetworkAccessManager network;
    QNetworkRequest request{QUrl("https://hist.databento.com/v0/metadata.list_datasets")};
    request.setRawHeader("Authorization", "Basic " + (key + ":").toBase64());
    QNetworkReply *reply = network.get(request);
    QEventLoop loop;
    m_loop = &loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(8000);
    loop.exec();
    m_loop = nullptr;
    if (m_abort) {
        reply->abort();
        reply->deleteLater();
        return {};
    }
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray body = reply->readAll();
    const QString failure = reply->errorString();
    reply->deleteLater();
    if (status == 401 || status == 403) {
        *code = "rejected";
        return {};
    }
    if (status == 0) {
        *code = "route";
        *arg = "hist.databento.com";
        if (!failure.isEmpty())
            *arg = failure;
        return {};
    }
    const QJsonDocument document = QJsonDocument::fromJson(body);
    QStringList markets;
    if (document.isArray()) {
        for (const QJsonValue &value : document.array()) {
            if (value.isString() && !value.toString().isEmpty())
                markets.append(value.toString());
            else if (value.isObject()) {
                const QString name = value.toObject().value("dataset").toString();
                if (!name.isEmpty())
                    markets.append(name);
            }
        }
    } else if (document.isObject()) {
        markets = document.object().keys();
    }
    if (markets.isEmpty())
        *code = "empty";
    return markets;
}

void LiveWorker::run() {
    Job job;
    {
        QMutexLocker lock(&m_mutex);
        job = m_job;
        m_errorCode.clear();
        m_errorArg.clear();
        m_heard.clear();
        m_symbols.clear();
        m_pairs.clear();
        m_done = false;
        m_phase = WaitCram;
        m_buffer.clear();
    }
    m_mailbox.reset();
    if (m_abort) {
        fail("aborted");
        return;
    }
    if (job.kind == Job::Discover) {
        QString code, arg;
        const QStringList markets = fetchDatasets(job.key.toUtf8(), &code, &arg);
        {
            QMutexLocker lock(&m_mutex);
            m_busy = false;
            m_done = true;
        }
        if (!m_abort)
            emit marketsListed(markets, code, arg);
        return;
    }

    const QString host = job.host.isEmpty() ? gatewayHost(job.dataset) : job.host;
    const int port = job.port > 0 ? job.port : 13000;
    m_endpoint = host;
    m_socket = new QTcpSocket(this);
    connect(m_socket, &QTcpSocket::readyRead, this, [this] {
        if (!m_socket)
            return;
        m_buffer += m_socket->readAll();
        if (m_buffer.contains('\0')) {
            fail("binary");
            return;
        }
        if (m_buffer.size() > 8 * 1024 * 1024 && !m_buffer.contains('\n')) {
            fail("line");
            return;
        }
        while (m_socket) {
            const int newline = m_buffer.indexOf('\n');
            if (newline < 0)
                break;
            QByteArray line = m_buffer.left(newline);
            m_buffer.remove(0, newline + 1);
            if (line.endsWith('\r'))
                line.chop(1);
            if (!line.isEmpty())
                handle(line);
        }
    });
    connect(m_socket, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError error) {
        if (m_done || (error == QAbstractSocket::RemoteHostClosedError && m_phase == Streaming)) {
            if (!m_done && m_phase == Streaming)
                QMetaObject::invokeMethod(this, "finish", Qt::QueuedConnection);
            return;
        }
        if (m_done)
            return;
        if (m_phase == Streaming) {
            QMetaObject::invokeMethod(this, "finish", Qt::QueuedConnection);
            return;
        }
        fail("route", m_endpoint);
    });
    m_budget = new QTimer(this);
    m_budget->setSingleShot(true);
    connect(m_budget, &QTimer::timeout, this, &LiveWorker::finish);
    m_budget->start(qMax(1000, job.budgetMs));
    m_socket->connectToHost(host, port);
}

void LiveWorker::handle(const QByteArray &line) {
    if (m_phase == WaitCram) {
        const QHash<QString, QString> fields = parseControl(QString::fromUtf8(line));
        if (!fields.contains("cram"))
            return;
        const QByteArray auth = "auth=" + cramResponse(fields.value("cram").toUtf8(), m_job.key.toUtf8())
            + "|dataset=" + m_job.dataset.toUtf8() + "|encoding=json|ts_out=0|slow_reader=skip\n";
        m_socket->write(auth);
        m_phase = WaitAuth;
        return;
    }
    if (m_phase == WaitAuth) {
        if (!line.isEmpty() && line.at(0) == '{') {
            const LiveEvent event = parseLiveLine(line);
            fail("rejected", event.error);
            return;
        }
        const QHash<QString, QString> fields = parseControl(QString::fromUtf8(line));
        if (fields.value("success") == "1") {
            const QStringList lines = subscribeLines(m_job.schema, m_job.stype, m_job.symbols, m_job.startNs, 500);
            for (const QString &subscribe : lines)
                m_socket->write(subscribe.toUtf8() + "\n");
            m_socket->write("start_session=1\n");
            m_phase = Streaming;
            return;
        }
        if (fields.contains("success") || fields.contains("error") || line.contains("auth"))
            fail("rejected");
        return;
    }
    if (m_phase != Streaming)
        return;
    const LiveEvent event = parseLiveLine(line);
    if (event.kind == LiveEvent::Error) {
        // A record-level error should not drop the bars already in hand.
        QMutexLocker lock(&m_mutex);
        if (m_errorCode.isEmpty()) {
            m_errorCode = "gateway";
            m_errorArg = event.error;
        }
        return;
    }
    if (event.kind != LiveEvent::Bar && event.kind != LiveEvent::Mapping)
        return;
    // OHLCV records name the instrument by id. The symbol arrives on a mapping
    // record, often a different line, and later bars have to wear that name.
    if (event.instrumentId != 0) {
        if (!event.symbol.isEmpty())
            m_symbols.insert(event.instrumentId, event.symbol);
        if (!event.pair.isEmpty())
            m_pairs.insert(event.instrumentId, event.pair);
    }
    Tick tick;
    tick.market = m_job.dataset;
    tick.symbol = event.symbol.isEmpty() ? m_symbols.value(event.instrumentId) : event.symbol;
    tick.pair = event.pair.isEmpty() ? m_pairs.value(event.instrumentId) : event.pair;
    tick.instrumentId = event.instrumentId;
    if (event.kind == LiveEvent::Bar) {
        tick.tsNs = event.tsNs;
        tick.close = event.close;
    }
    m_mailbox.push(tick, m_job.seriesCap);
    if (!tick.symbol.isEmpty()) {
        QMutexLocker lock(&m_mutex);
        const QString row = tick.symbol + "\t" + tick.pair;
        if (!m_heard.contains(row) && m_heard.size() < 200000)
            m_heard.append(row);
    }
    scheduleFlush();
}
