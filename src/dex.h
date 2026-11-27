#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVector>

#include "desk.h"

// A boosted or profiled token. Those endpoints name a chain and an address.
// They do not include the pair stats the desk shows.
struct DexToken {
    QString chain;
    QString address;
};

struct DexBatch {
    QString chain;
    QStringList addresses;
};

QVector<DexToken> dexTokens(const QByteArray &json);
// The busiest chains, capped, so a minute stays a handful of requests.
QVector<DexBatch> dexBatches(const QVector<DexToken> &tokens, int maxChains, int maxAddresses);

// Pair snapshots. The side is the sign of the six-hour move and the strength
// is that percent. This is not a drift t-stat: do not invent hourly bars for it.
QVector<Signal> parseDexPairs(const QByteArray &json, const QDateTime &now);

// One unauthenticated check. It runs on the worker thread and does not touch
// the window. abort() stops the request that is in flight.
class DexFetcher : public QObject {
    Q_OBJECT

public slots:
    void fetch();
    void abort();

signals:
    void ready(QByteArray body, bool ok);

private:
    QByteArray get(const QUrl &url, bool *ok);

    class QEventLoop *m_loop = nullptr;
    bool m_abort = false;
};
