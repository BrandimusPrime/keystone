#pragma once

#include <QHash>
#include <QMutex>
#include <QObject>
#include <QString>
#include <QStringList>

#include "desk.h"

// Databento live gateway, the raw socket protocol. One session is one dataset.
// https://databento.com/docs/api-live/message-flows

QByteArray cramResponse(const QByteArray &cram, const QByteArray &key);
QString gatewayHost(const QString &dataset);
QHash<QString, QString> parseControl(const QString &line);

// Symbols are chunked at `chunk`. Every line but the last carries `is_last=0`,
// which is the gateway's own rule for a subscription split across messages.
QStringList subscribeLines(const QString &schema, const QString &stype, const QStringList &symbols, qint64 startNs, int chunk);

struct LiveEvent {
    enum Kind { Ignore, Control, Mapping, Bar, Error } kind = Ignore;
    QHash<QString, QString> fields;
    QString symbol;
    QString pair;
    QString error;
    quint32 instrumentId = 0;
    qint64 tsNs = 0;
    double close = 0;
};

LiveEvent parseLiveLine(const QByteArray &line);
double scalePrice(double raw);
qint64 parseTimestamp(const QString &text);

QStringList fallbackMarkets();

// Owns the socket on whatever thread `post` is delivered to. The window only
// ever takes a batch; it does not read the socket.
class LiveWorker : public QObject {
    Q_OBJECT

public:
    struct Job {
        enum Kind { Discover, Scan } kind = Scan;
        QString dataset;
        QStringList symbols;
        QString schema = "ohlcv-1m";
        QString stype = "raw_symbol";
        qint64 startNs = 0;
        int budgetMs = 20000;
        QString key;
        int seriesCap = 8192;
        QString host;
        int port = 0;
    };

    void post(const Job &job);
    QVector<Tick> takeTicks();
    QStringList heard() const;
    int dropped() const;
    QString errorCode() const;
    QString errorArg() const;

public slots:
    void run();
    void abort();

signals:
    void batchReady();
    void stepFinished();
    void marketsListed(const QStringList &markets, const QString &errorCode, const QString &errorArg);

private slots:
    void finish();
    void flush();

private:
    void fail(const QString &code, const QString &arg = {});
    void handle(const QByteArray &line);
    void scheduleFlush();
    QStringList fetchDatasets(const QByteArray &key, QString *code, QString *arg);

    Job m_job;
    Mailbox m_mailbox;
    QHash<quint32, QString> m_symbols;
    QHash<quint32, QString> m_pairs;
    QStringList m_heard;
    QString m_errorCode;
    QString m_errorArg;
    QByteArray m_buffer;
    QString m_endpoint;
    class QTcpSocket *m_socket = nullptr;
    class QTimer *m_budget = nullptr;
    class QEventLoop *m_loop = nullptr;
    enum Phase { Idle, WaitCram, WaitAuth, Streaming } m_phase = Idle;
    bool m_busy = false;
    bool m_done = false;
    bool m_abort = false;
    bool m_flushQueued = false;
    mutable QMutex m_mutex;
};
